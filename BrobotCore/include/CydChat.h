#pragma once

// CHAT: perguntas para uma IA na nuvem, direto da placa (sem o notebook).
// Duas opcoes, escolhidas na pagina /chat:
//  - Groq (modelo aberto openai/gpt-oss-20b), com plano gratuito: o padrao.
//    (O Gemini do Google foi tentado e nao funcionou nesta placa: a conexao
//    segura com os servidores do Google falha por memoria ou trava.)
//  - Claude da Anthropic (Claude Haiku 5.5), pago por uso.
// Nada roda na placa alem da tela: a pergunta vai por HTTPS e a resposta
// volta curta, em texto simples. As chaves ficam so na placa (Preferences
// "chat"), gravadas pela pagina http://<placa>/chat; a placa nunca mostra uma
// chave inteira.
//
// Tela (menu > CHAT): teclado na tela para digitar; ENVIAR manda; a resposta
// aparece com rolagem. A pagina /chat tambem deixa perguntar pelo celular.
// Enquanto pergunta, a conexao do Spotify fica fechada (falta memoria para
// as duas conexoes seguras ao mesmo tempo).

#include <Arduino.h>
#include <functional>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include "IDisplay.h"
#include "CydChatCA.h"

class CydChat {
public:
    // Fecha (true) ou libera (false) a conexao do Spotify; true = ja fechada.
    std::function<bool(bool)> quietNet;

    void begin() {
        Preferences p;
        p.begin("chat", true);
        _apiKey = p.getString("key", "");
        _groqKey = p.getString("qkey", "");
        _groq = p.getString("prov", "groq") != "claude";
        p.end();
        _token = String(esp_random(), HEX);
    }

    // Chamado pela task do Spotify a cada giro: a pergunta roda nela (a mesma
    // task que ja faz HTTPS com sucesso), sem uma task propria de 10 KB.
    void service() {
        if (_state != SENDING) return;
        String answer;
        if (!hasKey()) answer = String("Falta a chave do ") + (_groq ? "Groq" : "Claude") + ". Configure em http://" + WiFi.localIP().toString() + "/chat";
        else if (WiFi.status() != WL_CONNECTED) answer = "Sem Wi-Fi.";
        else answer = request(_question);
        String clean = toScreen(answer);
        strlcpy(_answer, clean.c_str(), sizeof(_answer));
        if (answer.length() && !answer.startsWith("Erro") && !answer.startsWith("Falta")) {
            _lastQ = _question;
            _lastA = answer.substring(0, 600);
        }
        _lineCount = countLines(_answer);
        _fromWeb = false;
        _state = DONE;
    }

    bool hasKey() const { return (_groq ? _groqKey : _apiKey).length() > 0; }
    bool busy() const { return _state == SENDING; }

    // --- tela ----------------------------------------------------------------
    // Toque (borda de subida) no canvas 160x128. Retorna true para sair.
    bool touch(int lx, int ly) {
        if (_view == VIEW_ANSWER) {
            if (ly < BTN_Y - 4) return false;
            for (int i = 0; i < 4; i++) {
                if (lx < btnX(i) || lx >= btnX(i) + BTN_W) continue;
                if (i == 0 && _scroll > 0) _scroll -= 3;
                else if (i == 1 && _scroll + LINES < _lineCount) _scroll += 3;
                else if (i == 2) { _view = VIEW_KEYS; _input = ""; }
                else if (i == 3) return true;
                if (_scroll < 0) _scroll = 0;
            }
            return false;
        }
        if (ly < KEY_Y) {  // linha do texto: VOLTAR no canto, ou ver a ultima resposta
            if (lx >= 118) return true;
            if (_answer[0]) { _view = VIEW_ANSWER; }
            return false;
        }
        int row = (ly - KEY_Y) / KEY_PITCH;
        if (row < 3) {
            int col = lx / 16;
            if (col > 9) col = 9;
            const char* keys = (_numbers ? NUM_ROWS : ABC_ROWS)[row];
            if (_input.length() < CHAT_INPUT_LEN) _input += keys[col];
            return false;
        }
        // linha de baixo: 123/ABC, ESPACO, APAGA, ENVIAR
        if (lx < 30) _numbers = !_numbers;
        else if (lx < 92) { if (_input.length() && _input.length() < CHAT_INPUT_LEN && !_input.endsWith(" ")) _input += ' '; }
        else if (lx < 124) { if (_input.length()) _input.remove(_input.length() - 1); }
        else ask(_input);
        return false;
    }

    void render(IDisplay& d, uint8_t r, uint8_t g, uint8_t b) {
        if (_state == DONE && _view == VIEW_WAIT) { _view = VIEW_ANSWER; _scroll = 0; }
        if (_view == VIEW_KEYS) renderKeys(d, r, g, b);
        else renderAnswer(d, r, g, b);
    }

    // --- pagina web ----------------------------------------------------------
    void routes(WebServer& server) {
        _server = &server;
        server.on("/chat", HTTP_GET, [this]() { page(); });
        server.on("/chat/chave", HTTP_POST, [this]() {
            if (_server->arg("t") == _token) {
                bool groq = _server->arg("p") != "claude";
                String key = _server->arg("key");
                key.trim();
                if (_server->hasArg("apagar")) key = "";
                bool valid = key.length() == 0 || (groq ? key.startsWith("gsk_") : key.startsWith("sk-ant-"));
                if (valid) {
                    Preferences p;
                    p.begin("chat", false);
                    p.putString(groq ? "qkey" : "key", key);
                    p.end();
                    (groq ? _groqKey : _apiKey) = key;
                }
            }
            _server->sendHeader("Location", "/chat");
            _server->send(303);
        });
        server.on("/chat/provedor", HTTP_POST, [this]() {
            if (_server->arg("t") == _token && _state != SENDING) {
                _groq = _server->arg("p") != "claude";
                Preferences p;
                p.begin("chat", false);
                p.putString("prov", _groq ? "groq" : "claude");
                p.end();
                _lastQ = _lastA = "";
            }
            _server->sendHeader("Location", "/chat");
            _server->send(303);
        });
        server.on("/chat/perguntar", HTTP_POST, [this]() {
            if (_server->arg("t") == _token) {
                _fromWeb = true;
                ask(_server->arg("q"));
            }
            _server->sendHeader("Location", "/chat");
            _server->send(303);
        });
    }

private:
    enum State { IDLE, SENDING, DONE };
    enum View { VIEW_KEYS, VIEW_WAIT, VIEW_ANSWER };
    static constexpr const char* CLAUDE_MODEL = "claude-haiku-5-5";
    static constexpr const char* GROQ_MODEL = "openai/gpt-oss-20b";
    static constexpr const char* SYSTEM = "Voce e o Peemo, um robozinho de mesa simpatico. Responda em portugues do Brasil, "
                                          "em no maximo 3 frases curtas (ate 350 caracteres), texto simples, sem markdown, listas ou emojis.";
    static constexpr size_t CHAT_INPUT_LEN = 200, CHAT_ANSWER_LEN = 1400;
    static constexpr int KEY_Y = 22, KEY_PITCH = 19, KEY_H = 17, LINES = 8, COLS = 26;
    static constexpr int BTN_Y = 98, BTN_W = 37;
    static constexpr const char* ABC_ROWS[3] = {"qwertyuiop", "asdfghjkl?", "zxcvbnm,.!"};
    static constexpr const char* NUM_ROWS[3] = {"1234567890", "-+=/*():;\"", "@#$%&'_<>?"};

    String _apiKey, _groqKey, _token;
    volatile bool _groq = true;
    WebServer* _server = nullptr;
    String _input;
    bool _numbers = false, _fromWeb = false;
    volatile State _state = IDLE;
    View _view = VIEW_KEYS;
    char _question[CHAT_INPUT_LEN + 1] = "";
    char _answer[CHAT_ANSWER_LEN + 1] = "";
    // Memoria curta: a ultima pergunta e resposta vao junto, para perguntas
    // de continuacao ("e amanha?").
    String _lastQ, _lastA;
    int _scroll = 0, _lineCount = 0;
    unsigned long _sentAt = 0;

    static int btnX(int i) { return 3 + i * 39; }

    void ask(String q) {
        q.trim();
        if (!q.length() || _state == SENDING) return;
        strlcpy(_question, q.c_str(), sizeof(_question));
        _view = VIEW_WAIT;
        _sentAt = millis();
        _state = SENDING;  // por ultimo: a task le _question depois disto
    }

    // Uma pergunta para a IA. Retorna o texto ou "Erro ...".
    String request(const char* question) {
        // Roda na task do Spotify: fecha a conexao dele direto (sem esperar).
        unsigned long t0 = millis();
        if (quietNet) quietNet(true);
        bool groq = _groq;
        // Groq (formato OpenAI, o system vai como mensagem) e Claude usam a
        // mesma lista de mensagens; muda o cabecalho e o envelope.
        String history;
        if (_lastQ.length()) {
            history += "{\"role\":\"user\",\"content\":\"" + json(_lastQ) + "\"},";
            history += "{\"role\":\"assistant\",\"content\":\"" + json(_lastA) + "\"},";
        }
        history += "{\"role\":\"user\",\"content\":\"" + json(question) + "\"}";
        String body;
        if (groq) {
            body = String("{\"model\":\"") + GROQ_MODEL + "\",\"max_completion_tokens\":1024,\"reasoning_effort\":\"low\","
                   "\"messages\":[{\"role\":\"system\",\"content\":\"" + SYSTEM + "\"}," + history + "]}";
        } else {
            body = String("{\"model\":\"") + CLAUDE_MODEL + "\",\"max_tokens\":1024,\"output_config\":{\"effort\":\"low\"},\"system\":\"" + SYSTEM +
                   "\",\"messages\":[" + history + "]}";
        }

        String result;
        // Ate 2 tentativas: as vezes o aperto de mao do TLS empaca (rede); com
        // limite de 15 s, a segunda tentativa costuma passar.
        for (int attempt = 0; attempt < 2; attempt++) {
            if (attempt) { Serial.println("CHAT tentando de novo"); vTaskDelay(pdMS_TO_TICKS(500)); }
            result = "";
            NetworkClientSecure client;
            client.setHandshakeTimeout(15);  // padrao: 120 s (a placa ficava presa)
            // Esta placa (core 4.0.0) nao valida cadeias ECC como a do Groq (a
            // assinatura nao confere). Por escolha do usuario, o Groq vai sem
            // verificar o certificado: cifrado, mas sem conferir quem responde.
            if (groq) client.setInsecure();
            else client.setCACert(CYD_CHAT_CA);
            HTTPClient http;
            bool ok = groq ? http.begin(client, "https://api.groq.com/openai/v1/chat/completions")
                           : http.begin(client, "https://api.anthropic.com/v1/messages");
            if (!ok) {
                result = "Erro: nao consegui conectar.";
            } else {
                http.setConnectTimeout(10000);
                http.setTimeout(30000);
                http.setReuse(false);  // fecha a conexao no fim (aberta, prende chaves da criptografia)
                http.addHeader("content-type", "application/json");
                if (groq) {
                    http.addHeader("Authorization", "Bearer " + _groqKey);
                } else {
                    http.addHeader("anthropic-version", "2026-10-21");
                    http.addHeader("x-api-key", _apiKey);
                }
                int code = http.POST(body);
                String resp = code > 0 ? compact(http.getString()) : String();
                http.end();
                client.stop();
                Serial.printf("CHAT %s %d em %lu ms, livre=%u\n", groq ? "groq" : "claude", code, millis() - t0, (unsigned)ESP.getFreeHeap());
                if (code != 200 && resp.length()) Serial.printf("CHAT resposta: %.300s\n", resp.c_str());
                if (code < 0) {  // diagnostico: erro do TLS e se o nome resolve
                    char err[120] = "";
                    int e = client.lastError(err, sizeof(err));
                    IPAddress ip;
                    bool dns = WiFi.hostByName(groq ? "api.groq.com" : "api.anthropic.com", ip);
                    Serial.printf("CHAT tls=%d '%s' dns=%d %s maior=%u\n", e, err, dns, ip.toString().c_str(), (unsigned)ESP.getMaxAllocHeap());
                }
                if (code == 200) {
                    if (resp.indexOf("\"stop_reason\":\"refusal\"") >= 0) result = "Desculpe, nao posso responder isso.";
                    else if (groq) {  // choices[0].message.content
                        int m = resp.indexOf("\"message\":");
                        int c = m < 0 ? -1 : resp.indexOf("\"content\":\"", m);
                        if (c >= 0) result = unjson(resp, c + 11);
                    } else result = textBlock(resp, 0);
                    if (!result.length()) {
                        result = "Erro: resposta vazia.";
                        Serial.printf("CHAT resposta: %.300s\n", resp.c_str());
                    }
                } else if (code == 401 || code == 403) {
                    result = "Erro: chave da API invalida.";
                } else if (code == 429 || code == 529) {
                    result = groq ? "Erro: limite gratis atingido ou servico ocupado. Tente mais tarde." : "Erro: servico ocupado, tente de novo.";
                } else if (code < 0) {
                    result = "Erro de rede (" + String(code) + ").";
                } else {
                    String msg = field(resp, "\"message\":\"");
                    result = "Erro " + String(code) + (msg.length() ? ": " + msg : String());
                }
                if (code >= 0) break;  // so repete em erro de rede
            }
        }
        if (quietNet) quietNet(false);
        return result;
    }

    // Texto do primeiro bloco "text" (blocos de raciocinio vem antes, vazios).
    // Busca a partir de `from`; sem blocos com "type", pega o primeiro "text".
    static String textBlock(const String& resp, int from) {
        int at = from;
        for (;;) {
            int t = resp.indexOf("\"type\":\"text\"", at);
            if (t < 0) break;
            // o campo "text" pode vir antes ou depois de "type" no objeto
            int open = resp.lastIndexOf('{', t);
            int s = resp.indexOf("\"text\":\"", open);
            if (s >= 0) return unjson(resp, s + 8);
            at = t + 1;
        }
        int s = resp.indexOf("\"text\":\"", from);
        return s < 0 ? String() : unjson(resp, s + 8);
    }

    // Tira espacos e quebras de linha fora das strings (o Google manda o JSON
    // formatado; assim as buscas por "chave":"valor" funcionam nos dois).
    static String compact(const String& s) {
        String o;
        o.reserve(s.length());
        bool str = false;
        for (unsigned i = 0; i < s.length(); i++) {
            char c = s[i];
            if (str) {
                o += c;
                if (c == '\\' && i + 1 < s.length()) o += s[++i];
                else if (c == '"') str = false;
            } else if (c == '"') { str = true; o += c; }
            else if (c != ' ' && c != '\n' && c != '\r' && c != '\t') o += c;
        }
        return o;
    }

    static String field(const String& resp, const char* key) {
        int s = resp.indexOf(key);
        return s < 0 ? String() : unjson(resp, s + strlen(key));
    }

    // Le uma string JSON a partir de `i` (logo depois da aspa de abertura).
    static String unjson(const String& s, int i) {
        String o;
        for (; i < (int)s.length() && s[i] != '"'; i++) {
            char c = s[i];
            if (c != '\\') { o += c; continue; }
            if (++i >= (int)s.length()) break;
            c = s[i];
            if (c == 'n') o += '\n';
            else if (c == 't') o += ' ';
            else if (c == 'u' && i + 4 < (int)s.length()) {
                unsigned cp = strtoul(s.substring(i + 1, i + 5).c_str(), nullptr, 16);
                i += 4;
                if (cp < 0x80) o += (char)cp;
                else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
                else o += '?';
            } else o += c;  // \" \\ \/
        }
        return o;
    }

    static String json(const String& s) {
        String o;
        for (unsigned i = 0; i < s.length(); i++) {
            char c = s[i];
            if (c == '"' || c == '\\') { o += '\\'; o += c; }
            else if (c == '\n') o += "\\n";
            else if ((uint8_t)c < 0x20) o += ' ';
            else o += c;
        }
        return o;
    }

    // Deixa so o que a fonte da tela desenha: ASCII e letras com acento de
    // 2 bytes (a fonte cuida delas); tira emoji e outros simbolos.
    static String toScreen(const String& s) {
        String o;
        for (unsigned i = 0; i < s.length(); i++) {
            uint8_t c = s[i];
            if (c == '\r') continue;
            if (c < 0x80) { o += (char)c; continue; }
            if ((c == 0xC2 || c == 0xC3) && i + 1 < s.length()) { o += (char)c; o += s[++i]; continue; }
            if (c >= 0xC0) { while (i + 1 < s.length() && ((uint8_t)s[i + 1] & 0xC0) == 0x80) i++; }
        }
        o.trim();
        return o;
    }

    // Quebra o texto em linhas de ate COLS letras (acento = 2 bytes, 1 letra).
    // Chama out(inicio, bytes) por linha; retorna o numero de linhas.
    template <class Out>
    static int wrap(const char* t, Out out) {
        int lines = 0;
        while (*t) {
            if (*t == '\n') { out(t, 0); lines++; t++; continue; }
            int bytes = 0, glyphs = 0, cut = -1;
            while (t[bytes] && t[bytes] != '\n' && glyphs < COLS) {
                if (t[bytes] == ' ') cut = bytes;
                bytes += ((uint8_t)t[bytes] >= 0xC0) ? 2 : 1;
                glyphs++;
            }
            if (t[bytes] && t[bytes] != '\n' && t[bytes] != ' ' && cut > 0) bytes = cut;
            out(t, bytes);
            lines++;
            t += bytes;
            while (*t == ' ') t++;
            if (*t == '\n') t++;
        }
        return lines;
    }

    static int countLines(const char* t) {
        return wrap(t, [](const char*, int) {});
    }

    void renderKeys(IDisplay& d, uint8_t r, uint8_t g, uint8_t b) {
        // texto digitado (as ultimas letras), com cursor
        d.drawRoundedRect(1, 2, 114, 16, 3, r, g, b);
        String shown = _input.length() > 17 ? _input.substring(_input.length() - 17) : _input;
        if (!shown.length() && !_answer[0]) shown = hasKey() ? "Digite..." : "Sem chave da API";
        d.drawText((shown + ((millis() / 500) % 2 ? "_" : " ")).c_str(), 4, 6, 255, 255, 255);
        d.drawRoundedRect(118, 2, 41, 16, 3, 120, 120, 120);
        d.drawText("VOLTAR", 121, 6, 170, 170, 170);
        const char* const* rows = _numbers ? NUM_ROWS : ABC_ROWS;
        char key[2] = " ";
        for (int row = 0; row < 3; row++) {
            for (int col = 0; col < 10; col++) {
                int x = col * 16, y = KEY_Y + row * KEY_PITCH;
                d.drawRoundedRect(x + 1, y, 14, KEY_H, 2, r, g, b);
                key[0] = (char)toupper(rows[row][col]);
                d.drawText(key, x + 6, y + 5, 255, 255, 255);
            }
        }
        int y = KEY_Y + 3 * KEY_PITCH;
        const char* labels[4] = {_numbers ? "ABC" : "123", "ESPACO", "APAGA", "ENVIAR"};
        const int xs[5] = {0, 30, 92, 124, 160};
        for (int i = 0; i < 4; i++) {
            int w = xs[i + 1] - xs[i];
            bool send = i == 3;
            d.drawRoundedRect(xs[i] + 1, y, w - 2, 128 - y - 1, 3, r, g, b);
            if (send) d.drawRoundedRect(xs[i] + 2, y + 1, w - 4, 128 - y - 3, 2, r, g, b);
            d.drawText(labels[i], xs[i] + (w - (int)strlen(labels[i]) * 6) / 2, y + 12, 255, 255, 255);
        }
    }

    void renderAnswer(IDisplay& d, uint8_t r, uint8_t g, uint8_t b) {
        if (_state == SENDING) {
            d.drawText("CHAT", 6, 3, r, g, b);
            String q = _question;
            if (q.length() > 24) q = q.substring(0, 23) + "...";
            d.drawText(q.c_str(), 3, 24, 150, 150, 150);
            static const char* DOTS[4] = {"Pensando", "Pensando.", "Pensando..", "Pensando..."};
            d.drawText(DOTS[(millis() / 400) % 4], 40, 56, 255, 255, 255);
            char secs[16];
            snprintf(secs, sizeof(secs), "%lus", (millis() - _sentAt) / 1000);
            d.drawText(secs, 70, 72, 150, 150, 150);
            return;
        }
        int line = 0, y = 4;
        wrap(_answer, [&](const char* t, int n) {
            if (line >= _scroll && line < _scroll + LINES) {
                char buf[64];
                n = n < (int)sizeof(buf) - 1 ? n : (int)sizeof(buf) - 1;
                memcpy(buf, t, n);
                buf[n] = '\0';
                d.drawText(buf, 3, y, 255, 255, 255);
                y += 11;
            }
            line++;
        });
        const char* labels[4] = {"SOBE", "DESCE", "NOVA", "VOLTAR"};
        for (int i = 0; i < 4; i++) {
            bool off = (i == 0 && _scroll == 0) || (i == 1 && _scroll + LINES >= _lineCount);
            uint8_t c = off ? 70 : 255;
            d.drawRoundedRect(btnX(i), BTN_Y, BTN_W, 28, 3, off ? 70 : r, off ? 70 : g, off ? 70 : b);
            d.drawText(labels[i], btnX(i) + (BTN_W - (int)strlen(labels[i]) * 6 + 1) / 2, BTN_Y + 11, c, c, c);
        }
    }

    static String html(const String& s) {
        String o = s;
        o.replace("&", "&amp;");
        o.replace("<", "&lt;");
        o.replace("\"", "&quot;");
        return o;
    }

    void page() {
        WebServer& s = *_server;
        String p = F("<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>");
        if (_state == SENDING) p += F("<meta http-equiv=refresh content=2>");
        p += F("<title>Chat do Peemo</title><body style='font-family:sans-serif;max-width:480px;margin:auto;padding:12px'>"
               "<h2>Chat do Peemo</h2>");
        if (hasKey()) {
            p += "<form method=post action=/chat/perguntar><input type=hidden name=t value=" + _token +
                 "><input name=q maxlength=200 style='width:75%' placeholder='Pergunte algo' autofocus> <button>Enviar</button></form>";
            if (_state == SENDING) p += "<p><b>Voce:</b> " + html(_question) + "<p><i>Pensando...</i>";
            else if (_answer[0]) p += "<p><b>Voce:</b> " + html(_question) + "<p><b>Peemo:</b> " + html(_answer);
        }
        p += "<h3>IA usada</h3><form method=post action=/chat/provedor><input type=hidden name=t value=" + _token + ">"
             "<label><input type=radio name=p value=groq onchange=this.form.submit()" + String(_groq ? " checked" : "") +
             "> Groq (gratis com limite diario)</label><br><label><input type=radio name=p value=claude onchange=this.form.submit()" +
             String(_groq ? "" : " checked") + "> Claude (Anthropic, pago por uso)</label></form>";
        keyForm(p, true, "Chave do Groq",
                "Crie uma conta gratis em console.groq.com, va em API Keys e crie uma chave (comeca com gsk_). "
                "Aviso: a placa nao consegue verificar o certificado do Groq, entao a conexao vai sem essa verificacao.",
                "gsk_...");
        keyForm(p, false, "Chave do Claude", "Crie em console.anthropic.com (cobrado por pergunta).", "sk-ant-...");
        p += F("<p style='color:#777'>As chaves ficam so na placa. Qualquer pessoa na sua rede Wi-Fi consegue abrir esta pagina.");
        s.send(200, "text/html; charset=utf-8", p);
    }

    void keyForm(String& p, bool groq, const char* title, const char* help, const char* hint) {
        const String& key = groq ? _groqKey : _apiKey;
        p += String("<h3>") + title + "</h3>";
        if (key.length()) p += "<p>Configurada (termina em ..." + html(key.substring(key.length() - 4)) + ").";
        else p += String("<p>") + help;
        p += "<form method=post action=/chat/chave><input type=hidden name=t value=" + _token + "><input type=hidden name=p value=" +
             (groq ? "groq" : "claude") + "><input type=password name=key autocomplete=off placeholder='" + hint +
             "' style='width:70%'> <button>Salvar</button>";
        if (key.length()) p += F(" <button name=apagar value=1>Apagar</button>");
        p += F("</form>");
    }
};
