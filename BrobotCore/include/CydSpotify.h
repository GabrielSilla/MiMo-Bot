#pragma once

// Controle do Spotify direto pela CYD (Web API, OAuth PKCE, sem Client Secret).
// O login e feito pelo navegador numa pagina servida pela placa
// (http://IP-da-placa): o usuario informa o Client ID do app dele, autoriza no
// site do Spotify e cola de volta o endereco para onde foi redirecionado.
// Client ID e refresh token ficam na flash (Preferences "spotify").
// Tudo roda numa task propria; a tela so le uma copia do estado.

#include <Arduino.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include "CydDev.h"
#include "CydGallery.h"
#include "CydChat.h"
#include "psa/crypto.h"
#include "Personality.h"

struct CydSpotifyInfo {
    bool linked = false;    // ja autorizado
    bool loaded = false;    // ja houve uma resposta nesta abertura
    bool playing = false;
    bool active = false;    // ha um aparelho tocando/pausado
    int volume = -1;        // -1 = o aparelho nao deixa ajustar
    char ip[16] = "";
    char track[64] = "";
    char artist[48] = "";
    char device[24] = "";
    char error[27] = "";
};

class CydSpotify {
public:
    enum Command { NONE, PREVIOUS, PLAY_PAUSE, NEXT, VOL_DOWN, VOL_UP };

    // Atividade das IAs: usa este mesmo servidor web (rota /ai).
    CydGallery* gallery = nullptr;  // rotas /fotos
    CydChat* chat = nullptr;        // rotas /chat
    CydDev* dev = nullptr;

    void begin() {
        Preferences p;
        p.begin("spotify", true);
        _clientId = p.getString("cid", "");
        _refresh = p.getString("refresh", "");
        p.end();
        _info.linked = _refresh.length() > 0;
        xTaskCreatePinnedToCore(taskEntry, "spotify", 12288, this, 1, &_task, 0);
    }

    // Fecha a conexao com o Spotify (~40 KB) e para de consultar, para sobrar
    // memoria (fotos do cartao). Retorna true quando ja esta fechada; de outra
    // task, o pedido vale no proximo giro da task do Spotify.
    bool quiet(bool on) {
        _hold = on;
        if (!on) return true;
        if (xTaskGetCurrentTaskHandle() == _task) {  // pela pagina web: mesma task
            if (_apiClient) _apiClient->stop();
            _held = true;
        }
        return _held;
    }

    // Chamar todo loop(): enquanto algo toca, o Peemo danca (mesma porta do
    // MUSIC que o PC mandava) e mostra "musica - artista".
    void dance(Personality& personality, unsigned long now) {
        CydSpotifyInfo i = info();
        if (i.playing && i.track[0]) {
            char song[120];
            snprintf(song, sizeof(song), "%s - %s", i.track, i.artist);
            if (!_dancing || strcmp(song, _song) != 0) {
                strlcpy(_song, song, sizeof(_song));
                personality.onFaceCommand("MUSIC", now);
                personality.onMessageCommand(song, now);
                _dancing = true;
            }
        } else if (_dancing) {
            personality.onFaceCommand("IDLE_MEDIA", now);
            _dancing = false;
        }
    }

    // Consulta o Spotify a cada 3 s, so com a tela MUSICA aberta.
    void setActive(bool on) { _active = on; }
    void command(Command c) { if (c != NONE) _command = c; }

    CydSpotifyInfo info() {
        portENTER_CRITICAL(&_mux);
        CydSpotifyInfo copy = _info;
        portEXIT_CRITICAL(&_mux);
        return copy;
    }

private:
    static constexpr const char* REDIRECT = "http://127.0.0.1:8888/callback";

    portMUX_TYPE _mux = portMUX_INITIALIZER_UNLOCKED;
    CydSpotifyInfo _info;
    volatile bool _active = false, _hold = false, _held = false;
    TaskHandle_t _task = nullptr;
    volatile Command _command = NONE;
    bool _dancing = false;
    char _song[120] = "";
    int _failures = 0;
    String _clientId, _refresh, _access, _verifier, _state;
    unsigned long _accessUntil = 0, _nextPoll = 0;
    // Criados dentro da task: globais construidos antes do FreeRTOS tomam a
    // memoria que ele precisa para iniciar.
    WebServer* _server = nullptr;
    NetworkClientSecure* _apiClient = nullptr;
    HTTPClient* _api = nullptr;

    static void taskEntry(void* self) { static_cast<CydSpotify*>(self)->run(); }

    void run() {
        static WebServer server(80);
        static NetworkClientSecure apiClient;
        static HTTPClient api;
        _server = &server;
        _apiClient = &apiClient;
        _api = &api;
        bool serving = false, wasActive = false;
        _apiClient->useBuiltinCACertBundle();
        _api->setReuse(true);
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(30));
            if (chat) chat->service();  // pergunta do CHAT pendente (HTTPS nesta task)
            if (WiFi.status() != WL_CONNECTED) {
                if (_active) setError("Sem Wi-Fi");
                stopped();
                continue;
            }
            if (!serving) { startServer(); serving = true; }
            _server->handleClient();
            if (_hold) {  // fotos usando a memoria: conexao fechada, sem consultas
                if (!_held) { _apiClient->stop(); _held = true; }
                continue;
            }
            _held = false;

            // Fora da tela MUSICA nao consulta nem mantem conexao: libera ~40 KB
            // para o chat e as fotos (o Peemo deixa de dancar sozinho).
            if (!_active) {
                if (wasActive) { _apiClient->stop(); stopped(); }
                wasActive = false;
                _command = NONE;
                continue;
            } else if (!wasActive) {
                wasActive = true;
                _nextPoll = 0;
                portENTER_CRITICAL(&_mux);
                _info.error[0] = '\0';
                portEXIT_CRITICAL(&_mux);
            }
            String ip = WiFi.localIP().toString();
            portENTER_CRITICAL(&_mux);
            strlcpy(_info.ip, ip.c_str(), sizeof(_info.ip));
            portEXIT_CRITICAL(&_mux);
            if (!_refresh.length()) { stopped(); continue; }

            Command c = _command;
            if (c != NONE) {
                _command = NONE;
                execute(c);
                _nextPoll = millis() + 700;  // o Spotify demora um pouco a refletir
            } else if ((long)(millis() - _nextPoll) >= 0) {
                _nextPoll = millis() + (_active ? 3000 : 5000);
                poll();
            }
        }
    }

    // --- chamadas da API ---------------------------------------------------

    int call(const char* method, const String& path, String* body = nullptr) {
        if (!ensureAccess()) return -1;
        if (!_api->begin(*_apiClient, "https://api.spotify.com/v1/me/player" + path)) return -1;
        _api->setTimeout(8000);
        _api->addHeader("Authorization", "Bearer " + _access);
        if (strcmp(method, "GET") != 0) _api->addHeader("Content-Length", "0");
        int code = _api->sendRequest(method);
        // Le sempre o corpo, para a conexao poder ser reaproveitada.
        if (code > 0 && code != 204) {
            String response = _api->getString();
            if (body) *body = response;
        }
        _api->end();
        if (code == 401) _access = "";
        if (code == 429) _nextPoll = millis() + 30000;
        if (code < 0) _apiClient->stop();
        if ((code != 200 && code != 204) || strcmp(method, "GET") != 0)
            Serial.printf("SPOTIFY %s %s -> %d heap=%u\n", method, path.c_str(), code, (unsigned)ESP.getFreeHeap());
        return code;
    }

    void poll() {
        String body;
        int code = call("GET", "", &body);
        if (code == 204) {  // nada tocando em lugar nenhum
            portENTER_CRITICAL(&_mux);
            _info.loaded = true;
            _info.active = false;
            _info.playing = false;
            _info.error[0] = '\0';
            portEXIT_CRITICAL(&_mux);
            return;
        }
        if (code != 200) {
            setHttpError(code);
            if (++_failures >= 3) stopped();
            return;
        }
        _failures = 0;

        CydSpotifyInfo next = info();
        next.loaded = next.active = true;
        next.error[0] = '\0';
        next.track[0] = next.artist[0] = next.device[0] = '\0';
        next.volume = -1;
        const char* root = body.c_str();
        const char* v = member(root, "is_playing");
        next.playing = v && *v == 't';
        const char* device = member(root, "device");
        if (device && *device == '{') {
            text(member(device, "name"), next.device, sizeof(next.device));
            v = member(device, "volume_percent");
            const char* can = member(device, "supports_volume");
            if (v && isdigit((unsigned char)*v) && !(can && *can == 'f')) next.volume = atoi(v);
        }
        const char* item = member(root, "item");
        if (item && *item == '{') {
            text(member(item, "name"), next.track, sizeof(next.track));
            const char* artists = member(item, "artists");
            if (artists && *artists == '[') {
                const char* first = ws(artists + 1);
                if (*first == '{') text(member(first, "name"), next.artist, sizeof(next.artist));
            } else {  // podcast
                const char* show = member(item, "show");
                if (show && *show == '{') text(member(show, "name"), next.artist, sizeof(next.artist));
            }
        }
        portENTER_CRITICAL(&_mux);
        _info = next;
        portEXIT_CRITICAL(&_mux);
    }

    void execute(Command c) {
        CydSpotifyInfo now = info();
        int code = 0;
        if (c == PREVIOUS) code = call("POST", "/previous");
        else if (c == NEXT) code = call("POST", "/next");
        else if (c == PLAY_PAUSE) {
            code = call("PUT", now.playing ? "/pause" : "/play");
            if (code >= 200 && code < 300) {
                portENTER_CRITICAL(&_mux);
                _info.playing = !now.playing;
                portEXIT_CRITICAL(&_mux);
            }
        } else {
            if (now.volume < 0) return;
            int volume = constrain(now.volume + (c == VOL_UP ? 10 : -10), 0, 100);
            code = call("PUT", "/volume?volume_percent=" + String(volume));
            if (code >= 200 && code < 300) {
                portENTER_CRITICAL(&_mux);
                _info.volume = volume;
                portEXIT_CRITICAL(&_mux);
            }
        }
        if (code < 200 || code >= 300) setHttpError(code);
    }

    void stopped() {
        portENTER_CRITICAL(&_mux);
        _info.playing = false;
        portEXIT_CRITICAL(&_mux);
    }

    void setHttpError(int code) {
        char msg[27];
        if (code == 404) snprintf(msg, sizeof(msg), "Abra o Spotify e toque");
        else if (code == 403) snprintf(msg, sizeof(msg), "Aparelho nao permite");
        else if (code == 429) snprintf(msg, sizeof(msg), "Muitos pedidos, aguarde");
        else if (!_refresh.length()) snprintf(msg, sizeof(msg), "Login expirou");
        else snprintf(msg, sizeof(msg), "Falha no Spotify (%d)", code);
        setError(msg);
    }

    void setError(const char* msg) {
        portENTER_CRITICAL(&_mux);
        strlcpy(_info.error, msg, sizeof(_info.error));
        portEXIT_CRITICAL(&_mux);
    }

    // --- tokens ------------------------------------------------------------

    bool ensureAccess() {
        if (_access.length() && (long)(millis() - _accessUntil) < 0) return true;
        _apiClient->stop();  // um TLS por vez
        return token("grant_type=refresh_token&refresh_token=" + _refresh + "&client_id=" + _clientId);
    }

    bool token(const String& form) {
        NetworkClientSecure client;
        client.useBuiltinCACertBundle();
        HTTPClient http;
        if (!http.begin(client, "https://accounts.spotify.com/api/token")) return false;
        http.setTimeout(8000);
        http.addHeader("Content-Type", "application/x-www-form-urlencoded");
        int code = http.POST(form);
        String body = code > 0 ? http.getString() : String();
        http.end();
        Serial.printf("SPOTIFY token -> %d\n", code);
        if (code != 200) {
            if (code == 400 && body.indexOf("invalid_grant") >= 0) forget();  // expirou (6 meses)
            return false;
        }
        char value[600];
        text(member(body.c_str(), "access_token"), value, sizeof(value));
        _access = value;
        const char* expires = member(body.c_str(), "expires_in");
        _accessUntil = millis() + ((expires ? atol(expires) : 3600) - 60) * 1000UL;
        text(member(body.c_str(), "refresh_token"), value, sizeof(value));
        if (value[0] && _refresh != value) {  // no PKCE ele e trocado a cada uso
            _refresh = value;
            save();
        }
        return _access.length() > 0;
    }

    void save() {
        Preferences p;
        p.begin("spotify", false);
        p.putString("cid", _clientId);
        p.putString("refresh", _refresh);
        p.end();
        portENTER_CRITICAL(&_mux);
        _info.linked = _refresh.length() > 0;
        portEXIT_CRITICAL(&_mux);
    }

    void forget() {
        _refresh = "";
        _access = "";
        save();
    }

    // --- pagina de configuracao --------------------------------------------

    static String randomText(int length) {
        static const char SET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
        String s;
        for (int i = 0; i < length; i++) s += SET[esp_random() % (sizeof(SET) - 1)];
        return s;
    }

    // Desafio PKCE: base64url (sem '=') do SHA-256 do verificador.
    static String challenge(const String& verifier) {
        static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        uint8_t hash[32];
        size_t size = 0;
        psa_crypto_init();
        if (psa_hash_compute(PSA_ALG_SHA_256, reinterpret_cast<const uint8_t*>(verifier.c_str()), verifier.length(),
                             hash, sizeof(hash), &size) != PSA_SUCCESS) return String();
        String s;
        uint32_t bits = 0;
        int count = 0;
        for (size_t i = 0; i < size; i++) {
            bits = (bits << 8) | hash[i];
            count += 8;
            while (count >= 6) { count -= 6; s += B64[(bits >> count) & 63]; }
        }
        if (count) s += B64[(bits << (6 - count)) & 63];
        return s;
    }

    // Valor de um parametro dentro do endereco colado (so caracteres seguros).
    static String param(const String& url, const char* name) {
        String key = String(name) + "=";
        int at = url.indexOf("?" + key);
        if (at < 0) at = url.indexOf("&" + key);
        if (at < 0) return String();
        String value;
        for (unsigned i = at + 1 + key.length(); i < url.length(); i++) {
            char c = url[i];
            if (!isalnum((unsigned char)c) && c != '-' && c != '_') break;
            value += c;
        }
        return value;
    }

    void page(const String& content) {
        _server->send(200, "text/html; charset=utf-8",
                     "<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>"
                     "<title>Peemo + Spotify</title><body style='font-family:sans-serif;max-width:32em;margin:auto;padding:1em'>"
                     "<h2>Peemo + Spotify</h2>" + content);
    }

    String startForm() {
        return String("<p>") + (_refresh.length() ? "Conectado. Para refazer o login:" : "Informe o Client ID do seu app:") +
               "</p><form method=post action=/login><input name=cid size=34 value='" + _clientId +
               "'> <button>Continuar</button></form>"
               "<p>No app do Spotify, cadastre o endereço de retorno <code>" + REDIRECT + "</code></p>" +
               (_refresh.length() ? "<form method=post action=/sair><button>Desconectar</button></form>" : "");
    }

    void startServer() {
        _server->on("/", HTTP_GET, [this]() { page(startForm()); });
        if (gallery) gallery->routes(*_server);
        if (chat) chat->routes(*_server);
        _server->on("/sair", HTTP_POST, [this]() {
            forget();
            page("<p>Desconectado.</p>" + startForm());
        });
        _server->on("/login", HTTP_POST, [this]() {
            String cid = _server->arg("cid");
            cid.trim();
            bool ok = cid.length() >= 16 && cid.length() <= 64;
            for (unsigned i = 0; ok && i < cid.length(); i++) ok = isalnum((unsigned char)cid[i]);
            if (!ok) { page("<p>Client ID inválido.</p>" + startForm()); return; }
            if (cid != _clientId) forget();  // o token antigo era de outro app
            _clientId = cid;
            _verifier = randomText(64);
            _state = randomText(16);
            String url = "https://accounts.spotify.com/authorize?response_type=code&client_id=" + cid +
                         "&scope=user-read-playback-state%20user-modify-playback-state"
                         "&redirect_uri=http%3A%2F%2F127.0.0.1%3A8888%2Fcallback"
                         "&code_challenge_method=S256&code_challenge=" + challenge(_verifier) + "&state=" + _state;
            page("<p>1. <a href='" + url + "' target=_blank>Autorizar no Spotify</a></p>"
                 "<p>2. O navegador vai mostrar um erro de página. Isso é esperado: copie o endereço "
                 "inteiro dela (começa com http://127.0.0.1) e cole aqui.</p>"
                 "<form method=post action=/done><input name=url size=34> <button>Conectar</button></form>");
        });
        _server->on("/done", HTTP_POST, [this]() {
            String url = _server->arg("url");
            String code = param(url, "code");
            if (!code.length() || !_verifier.length() || param(url, "state") != _state) {
                page("<p>Endereço não reconhecido. Comece de novo.</p>" + startForm());
                return;
            }
            _apiClient->stop();
            _access = "";
            bool ok = token("grant_type=authorization_code&code=" + code +
                            "&redirect_uri=http%3A%2F%2F127.0.0.1%3A8888%2Fcallback&client_id=" + _clientId +
                            "&code_verifier=" + _verifier) && _refresh.length();
            page(ok ? String("<p><b>Pronto!</b> Abra MUSICA no menu do Peemo.</p>")
                    : "<p>O Spotify recusou. Confira o Client ID e tente de novo.</p>" + startForm());
        });
        _server->on("/ai", HTTP_GET, [this]() {
            if (dev) dev->push(_server->arg("s").c_str(), _server->arg("k").c_str(), _server->arg("t").c_str());
            _server->send(200, "text/plain", "ok");
        });
        _server->begin();
        if (MDNS.begin("peemo")) MDNS.addService("http", "tcp", 80);  // http://peemo.local
    }

    // --- leitura minima de JSON --------------------------------------------

    static const char* ws(const char* p) {
        while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
        return p;
    }

    static const char* skipString(const char* p) {  // p na aspa inicial
        for (p++; *p && *p != '"'; p++)
            if (*p == '\\' && p[1]) p++;
        return *p ? p + 1 : p;
    }

    static const char* skipValue(const char* p) {
        if (*p == '"') return skipString(p);
        int depth = 0;
        while (*p) {
            if (*p == '"') { p = skipString(p); continue; }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') {
                if (depth == 0) return p;
                if (--depth == 0) return p + 1;
            } else if (*p == ',' && depth == 0) return p;
            p++;
        }
        return p;
    }

    // Valor de `key` direto no objeto (ignora os objetos de dentro).
    static const char* member(const char* obj, const char* key) {
        if (!obj) return nullptr;
        const char* p = ws(obj);
        if (*p != '{') return nullptr;
        p = ws(p + 1);
        size_t length = strlen(key);
        while (*p == '"') {
            const char* name = p + 1;
            const char* end = skipString(p);
            p = ws(end);
            if (*p != ':') break;
            p = ws(p + 1);
            if ((size_t)(end - 1 - name) == length && !strncmp(name, key, length)) return p;
            p = ws(skipValue(p));
            if (*p != ',') break;
            p = ws(p + 1);
        }
        return nullptr;
    }

    // Copia uma string JSON como ASCII (a fonte da tela nao tem acentos).
    static void text(const char* p, char* out, size_t size) {
        size_t n = 0;
        if (p && *p == '"') {
            for (p++; *p && *p != '"' && n + 1 < size;) {
                uint32_t c = (uint8_t)*p++;
                if (c == '\\' && *p) {
                    c = (uint8_t)*p++;
                    if (c == 'u') {
                        char hex[5] = {0};
                        for (int i = 0; i < 4 && *p; i++) hex[i] = *p++;
                        c = strtoul(hex, nullptr, 16);
                    } else if (c == 'n' || c == 't') c = ' ';
                } else if (c >= 0xC0) {  // UTF-8
                    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
                    c &= 0x3F >> extra;
                    while (extra-- && (*p & 0xC0) == 0x80) c = (c << 6) | (*p++ & 0x3F);
                }
                static const char LATIN[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
                if (c >= 32 && c < 127) out[n++] = c;
                else if (c >= 0xC0 && c <= 0xFF) out[n++] = LATIN[c - 0xC0];
                else if (c == 0x2018 || c == 0x2019) out[n++] = '\'';
                else if (c == 0x201C || c == 0x201D) out[n++] = '"';
                else if (c == 0x2013 || c == 0x2014) out[n++] = '-';
                else if (c < 0x2000) out[n++] = '?';
            }
        }
        out[n] = '\0';
    }
};
