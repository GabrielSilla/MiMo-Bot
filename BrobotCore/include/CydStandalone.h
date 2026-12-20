#pragma once

// CYD sem PC: a propria placa busca hora (NTP), cidade fixa (Assis-SP),
// clima e fuso (open-meteo.com), mede a rede e faz os lembretes que o Brobot.Sender
// fazia. Tudo entra na Personality pelas mesmas portas dos comandos do PC.
// A parte de rede roda numa task separada para nao travar a animacao.

#include <Arduino.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <time.h>
#include "lwip/etharp.h"
#include "lwip/netif.h"
#include "lwip/tcpip.h"
#include "DeviceSettings.h"
#include "Personality.h"

// Escrito pela task de rede, lido pelo loop (campos simples; o nome da cidade
// so e lido depois de `located`).
struct CydNetInfo {
    volatile bool located = false;
    char city[32] = "";
    volatile bool hasWeather = false;
    volatile int tempC = 0;
    volatile int weatherCode = 0;
    volatile int internetMs = -2;  // -2 = ainda nao mediu, -1 = sem conexao
    volatile int devices = -1;     // -1 = ainda procurando
    volatile int speedKbps = -2;   // -2 = nao medida, -1 = falhou, -3 = medindo
    // Previsao: hoje e os 3 dias seguintes.
    static const int DAYS = 4;
    volatile int days = 0;
    int8_t maxC[DAYS] = {}, minC[DAYS] = {};
    uint8_t dayCode[DAYS] = {}, rainPct[DAYS] = {};
};

class CydStandalone {
public:
    const CydNetInfo& info() const { return _info; }

    // Lembretes (menu AVISOS): 0 = desligado.
    int waterMin() const { return _waterMin; }
    int pauseMin() const { return _pauseMin; }
    bool thoughts() const { return _thoughts; }
    void cycleWater(unsigned long now) { _waterMin = nextInterval(_waterMin); _lastWaterAt = now; saveNumber("water", _waterMin); }
    void cyclePause(unsigned long now) { _pauseMin = nextInterval(_pauseMin); _lastBreakAt = now; saveNumber("pause", _pauseMin); }
    void toggleThoughts(unsigned long now) { _thoughts = !_thoughts; _lastThoughtAt = now; saveNumber("frases", _thoughts); }

    bool showWeather() const { return _showWeather; }
    bool nightQuiet() const { return _nightQuiet; }
    void toggleShowWeather() { _showWeather = !_showWeather; _lastSyncAt = 0; saveNumber("tempo", _showWeather); }
    void toggleNightQuiet() { _nightQuiet = !_nightQuiet; _lastSyncAt = 0; saveNumber("noite", _nightQuiet); }

    // Nome curto do tempo para a tela CLIMA.
    static const char* conditionName(int code) {
        if (code <= 1) return "Sol";
        if (code <= 3) return "Nublado";
        if (code <= 48) return "Neblina";
        if (code >= 95) return "Temporal";
        if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "Neve";
        return "Chuva";
    }

    void requestSpeedTest() { if (_info.speedKbps != -3) { _info.speedKbps = -3; _speedWanted = true; } }

    // Liga/desliga o radio (nao e salvo: ao reiniciar ele volta ligado).
    static bool wifiOn() { return WiFi.getMode() != WIFI_OFF; }
    static void toggleWifi() {
        if (wifiOn()) {
            WiFi.disconnect(true);
            WiFi.mode(WIFI_OFF);
        } else {
            WiFi.mode(WIFI_STA);
            WiFi.setSleep(false);
            WiFi.setAutoReconnect(true);
            WiFi.begin();  // ultima rede usada
        }
    }

    // Cidade do clima (coordenadas do geocoding do open-meteo).
    static constexpr const char* CITY = "Assis-SP";
    static constexpr float CITY_LAT = -22.6617f;
    static constexpr float CITY_LON = -50.4122f;

    // Depois de personality.begin(): recupera o que foi escolhido no menu e
    // inicia a task de rede.
    void begin(Personality& personality, DeviceSettings& settings, unsigned long now) {
        Preferences prefs;
        prefs.begin("cydui", true);
        String theme = prefs.getString("theme", "");
        String color = prefs.getString("color", "");
        String bright = prefs.getString("bright", "");
        String crt = prefs.getString("crt", "");
        _waterMin = prefs.getInt("water", 45);
        _pauseMin = prefs.getInt("pause", 60);
        _thoughts = prefs.getInt("frases", 1) != 0;
        _showWeather = prefs.getInt("tempo", 1) != 0;
        _nightQuiet = prefs.getInt("noite", 1) != 0;
        prefs.end();
        if (theme.length()) personality.onThemeCommand(theme.c_str(), now);
        if (color.length()) personality.onClassicColorCommand(color.c_str());
        if (bright.length()) settings.onBrightnessCommand(bright.c_str());
        if (crt.length()) settings.onScanlinesCommand(crt.c_str());
        _lastBreakAt = _lastThoughtAt = _lastWaterAt = now;
        strlcpy(_info.city, CITY, sizeof(_info.city));
        _info.located = true;
        configTime(-3 * 3600, 0, "pool.ntp.org", "time.google.com");  // Brasilia; o clima confirma o fuso
        xTaskCreatePinnedToCore(taskEntry, "cydnet", 8192, this, 1, nullptr, 0);
    }

    static void save(const char* key, const char* value) {
        Preferences prefs;
        prefs.begin("cydui", false);
        prefs.putString(key, value);
        prefs.end();
    }

    // Todo loop(). Hora e clima seguem da placa mesmo com o PC conectado (o
    // Sender podia apaga-los); frases e lembretes ficam com o Sender.
    // `focus`: Pomodoro contando (ele ja cuida das pausas); `quiet`: sem frases.
    void update(Personality& personality, unsigned long now, bool pcConnected, bool idle, bool focus, bool quiet) {
        if (_lastSyncAt == 0 || now - _lastSyncAt >= 2000) {
            _lastSyncAt = now | 1;
            struct tm t;
            bool hasTime = _info.located && getLocalTime(&t, 0);
            if (hasTime) {
                char buf[8];
                snprintf(buf, sizeof(buf), "%02d:%02d", t.tm_hour, t.tm_min);
                personality.onTimeCommand(buf, now);
            }
            if (_info.hasWeather) {
                char buf[16];
                snprintf(buf, sizeof(buf), "%d %s", (int)_info.tempC, condition(_info.weatherCode));
                personality.onWeatherCommand(_showWeather ? buf : "", now);
            }
            _night = _nightQuiet && hasTime && (t.tm_hour >= 23 || t.tm_hour < 7);
        }
        if (_messageAt != 0 && now - _messageAt >= THOUGHT_SHOW_MS) {
            _messageAt = 0;
            personality.onMessageCommand("", now);
        }
        if (pcConnected || !idle || _night) return;
        if (focus) _lastBreakAt = now;
        bool water = _waterMin && now - _lastWaterAt >= _waterMin * 60000UL;
        bool pause = _pauseMin && now - _lastBreakAt >= _pauseMin * 60000UL;
        if (water || pause) {
            if (water) _lastWaterAt = now;
            if (pause) _lastBreakAt = now;
            _lastThoughtAt = now;
            personality.onNotifyCommand(water && pause ? "HAPPY Hora de uma pausa! Levante e beba agua."
                                        : water        ? "HAPPY Hora de beber agua!"
                                                       : "HAPPY Levante e se alongue um pouco!", now);
        } else if (_thoughts && !quiet && now - _lastThoughtAt >= THOUGHT_EVERY_MS) {
            _lastThoughtAt = _messageAt = now;
            static const char* const PHRASES[] = {
                "Ja bebeu agua hoje?", "Estou de olho em voce.", "Um passo de cada vez.",
                "Alonga esse pescoco!", "Bip bop. Tudo certo.", "Voce esta indo bem.",
                "Pisca os olhos um pouco.", "Gosto da sua companhia."};
            personality.onMessageCommand(PHRASES[random(sizeof(PHRASES) / sizeof(PHRASES[0]))], now);
        }
    }

private:
    int _waterMin = 45, _pauseMin = 60;
    bool _thoughts = true;
    bool _showWeather = true, _nightQuiet = true;
    unsigned long _lastWaterAt = 0;

    static int nextInterval(int m) { return m == 0 ? 30 : m == 30 ? 45 : m == 45 ? 60 : m == 60 ? 90 : 0; }
    static void saveNumber(const char* key, int value) {
        Preferences prefs;
        prefs.begin("cydui", false);
        prefs.putInt(key, value);
        prefs.end();
    }

    // Vetor "chave":[...] do JSON, a partir de `from`; devolve quantos leu.
    static int jsonArray(const String& body, const char* key, float* out, int max, int from) {
        String k = String("\"") + key + "\":[";
        int i = body.indexOf(k, from);
        if (i < 0) return 0;
        i += k.length();
        int end = body.indexOf(']', i), n = 0;
        while (n < max && i < end) {
            out[n++] = body.substring(i, end).toFloat();
            int comma = body.indexOf(',', i);
            if (comma < 0 || comma > end) break;
            i = comma + 1;
        }
        return n;
    }

    static const unsigned long THOUGHT_EVERY_MS = 12UL * 60 * 1000;
    static const unsigned long THOUGHT_SHOW_MS = 10000;

    CydNetInfo _info;
    volatile bool _speedWanted = false;
    unsigned long _lastSyncAt = 0;
    unsigned long _lastBreakAt = 0;
    unsigned long _lastThoughtAt = 0;
    unsigned long _messageAt = 0;
    bool _night = false;

    // Codigo WMO (open-meteo) -> condicoes do comando WEATHER.
    static const char* condition(int code) {
        if (code <= 1) return "CLEAR";
        if (code <= 3) return "CLOUDY";
        if (code <= 48) return "FOG";
        if (code >= 95) return "STORM";
        if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "SNOW";
        return "RAIN";
    }

    static bool httpGet(const String& url, String& body) {
        HTTPClient http;
        http.setConnectTimeout(5000);
        http.setTimeout(5000);
        if (!http.begin(url)) return false;
        int status = http.GET();
        bool ok = status == 200;
        if (!ok) Serial.printf("NET http %d (%s), sinal %d dBm\n", status, HTTPClient::errorToString(status).c_str(), (int)WiFi.RSSI());
        if (ok) body = http.getString();
        http.end();
        return ok;
    }

    // Numero depois de "chave": a partir de `from` (JSON pequeno e conhecido).
    static bool jsonNumber(const String& body, const char* key, float& out, int from = 0) {
        String k = String("\"") + key + "\":";
        int i = body.indexOf(k, from);
        if (i < 0) return false;
        out = body.substring(i + k.length()).toFloat();
        return true;
    }

    bool fetchWeather() {
        String body;
        String url = "http://api.open-meteo.com/v1/forecast?latitude=" + String(CITY_LAT, 4) +
                     "&longitude=" + String(CITY_LON, 4) + "&current=temperature_2m,weather_code"
                     "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max&forecast_days=4&timezone=auto";
        if (!httpGet(url, body)) return false;
        int cur = body.indexOf("\"current\":");  // antes disso vem "current_units"
        float temp, code;
        if (cur < 0 || !jsonNumber(body, "temperature_2m", temp, cur) || !jsonNumber(body, "weather_code", code, cur)) return false;
        float offset;
        if (jsonNumber(body, "utc_offset_seconds", offset)) configTime((long)offset, 0, "pool.ntp.org", "time.google.com");
        _info.tempC = (int)lroundf(temp);
        _info.weatherCode = (int)code;
        _info.hasWeather = true;
        int daily = body.indexOf("\"daily\":");
        if (daily >= 0) {
            float c[CydNetInfo::DAYS], hi[CydNetInfo::DAYS], lo[CydNetInfo::DAYS], rain[CydNetInfo::DAYS] = {};
            int n = jsonArray(body, "weather_code", c, CydNetInfo::DAYS, daily);
            n = min(n, jsonArray(body, "temperature_2m_max", hi, CydNetInfo::DAYS, daily));
            n = min(n, jsonArray(body, "temperature_2m_min", lo, CydNetInfo::DAYS, daily));
            jsonArray(body, "precipitation_probability_max", rain, CydNetInfo::DAYS, daily);
            for (int i = 0; i < n; i++) {
                _info.dayCode[i] = (uint8_t)c[i];
                _info.maxC[i] = (int8_t)lroundf(hi[i]);
                _info.minC[i] = (int8_t)lroundf(lo[i]);
                _info.rainPct[i] = (uint8_t)rain[i];
            }
            _info.days = n;
            Serial.printf("NET previsao=%d dias, hoje %d/%dC chuva %d%%\n", n, _info.maxC[0], _info.minC[0], _info.rainPct[0]);
        }
        return true;
    }

    static int internetLatency() {
        WiFiClient c;
        unsigned long t0 = millis();
        if (!c.connect(IPAddress(1, 1, 1, 1), 443, 2000)) return -1;
        int ms = (int)(millis() - t0);
        c.stop();
        return ms;
    }

    // Conta quem responde ARP na /24 local, em lotes (a tabela ARP e pequena).
    static int countDevices() {
        IPAddress me = WiFi.localIP();
        int found = 0;
        for (int start = 1; start <= 254; start += 6) {
            if (WiFi.status() != WL_CONNECTED || netif_default == nullptr) return -1;
            ip4_addr_t ip;
            LOCK_TCPIP_CORE();
            for (int h = start; h < start + 6 && h <= 254; h++) {
                IP4_ADDR(&ip, me[0], me[1], me[2], h);
                if (h != me[3]) etharp_request(netif_default, &ip);
            }
            UNLOCK_TCPIP_CORE();
            vTaskDelay(pdMS_TO_TICKS(400));
            LOCK_TCPIP_CORE();
            for (int h = start; h < start + 6 && h <= 254; h++) {
                IP4_ADDR(&ip, me[0], me[1], me[2], h);
                struct eth_addr* mac = nullptr;
                const ip4_addr_t* addr = nullptr;
                if (h != me[3] && etharp_find_addr(netif_default, &ip, &mac, &addr) >= 0) found++;
            }
            UNLOCK_TCPIP_CORE();
        }
        return found;
    }

    // Velocidade de download em kbit/s; -1 se falhar. A janela TCP do ESP32 e
    // pequena (~5,7 KB), entao uma conexao so passa quase todo o tempo esperando
    // o servidor: baixa por varias ao mesmo tempo durante 6 s.
    static int measureSpeed() {
        static const int CONNS = 4;
        static uint8_t buf[1460];
        WiFiClient clients[CONNS];
        int open = 0;
        for (int i = 0; i < CONNS; i++) {
            if (!clients[i].connect("speed.cloudflare.com", 80, 4000)) continue;
            clients[i].print("GET /__down?bytes=5000000 HTTP/1.1\r\nHost: speed.cloudflare.com\r\nConnection: close\r\n\r\n");
            open++;
        }
        size_t total = 0;
        unsigned long begin = millis(), first = 0, last = 0;
        while (open > 0 && millis() - begin < 7000) {
            bool got = false;
            for (int i = 0; i < CONNS; i++) {
                if (!clients[i].available()) continue;
                int n = clients[i].read(buf, sizeof(buf));
                if (n <= 0) continue;
                // Recusa do servidor (ex.: 429) nao conta como download.
                if (n > 12 && !memcmp(buf, "HTTP/1.1 ", 9) && memcmp(buf + 9, "200", 3)) {
                    clients[i].stop();
                    open--;
                    continue;
                }
                last = millis();
                if (!first) first = last;  // o relogio comeca no 1o byte
                total += n;
                got = true;
            }
            if (!got) vTaskDelay(1);
        }
        for (int i = 0; i < CONNS; i++) clients[i].stop();
        unsigned long ms = last - first;
        return (total < 10000 || ms == 0) ? -1 : (int)((uint64_t)total * 8 / ms);
    }

    static void taskEntry(void* self) { static_cast<CydStandalone*>(self)->netLoop(); }

    void netLoop() {
        unsigned long nextWeather = 0, nextPing = 0, nextScan = 15000;
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            if (_speedWanted) {
                _speedWanted = false;
                _info.speedKbps = WiFi.status() == WL_CONNECTED ? measureSpeed() : -1;
                Serial.printf("NET velocidade=%d kbps\n", (int)_info.speedKbps);
            }
            if (WiFi.status() != WL_CONNECTED) { _info.internetMs = -1; continue; }
            unsigned long now = millis();
            if (now >= nextWeather) {
                bool ok = fetchWeather();
                nextWeather = now + (ok ? 15UL * 60 * 1000 : 20000UL);
                if (ok) Serial.printf("NET clima=%dC codigo=%d internet=%dms\n", (int)_info.tempC, (int)_info.weatherCode, (int)_info.internetMs);
                else Serial.println("NET clima falhou");
            }
            if (now >= nextPing) {
                _info.internetMs = internetLatency();
                nextPing = now + 30000;
            }
            if (now >= nextScan) {
                _info.devices = countDevices();
                Serial.printf("NET aparelhos=%d internet=%dms\n", (int)_info.devices, (int)_info.internetMs);
                nextScan = millis() + 5UL * 60 * 1000;
            }
        }
    }
};
