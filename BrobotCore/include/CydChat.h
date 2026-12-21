#pragma once

// CHAT: perguntas para uma IA na nuvem, com o teclado na tela.
//
// Quem pergunta a IA e o Peemo Sender no notebook, nao a placa: esta placa nao
// consegue abrir as conexoes seguras dessas APIs (o core 4.0.0 nao valida
// certificados ECC e, com o uso, falta memoria interna para os dois blocos de
// 16 KB do TLS). Entao a placa manda a pergunta pela conexao que ja existe com
// o Sender e mostra a resposta:
//   placa -> Sender:  CHAT ASK <groq|claude> <chave> <pergunta>
//   Sender -> placa:  CHAT PART <pedaco>  (varios, ate 200 bytes cada)
//                     CHAT END            (resposta completa)
//                     CHAT ERR <texto>    (erro, mostrado no lugar)
// Sem o Sender conectado, a tela avisa para abri-lo.
//
// As chaves ficam na placa (Preferences "chat"), gravadas pela pagina
// http://<placa>/chat, e vao junto com cada pergunta para o Sender pela rede
// local (ou USB). O Sender nao as grava. A placa nunca mostra uma chave inteira.
// Opcoes: Groq (modelo aberto, gratis com limite) ou Claude Haiku (pago).

#include <Arduino.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include "IDisplay.h"

class CydChat {
public:
    void begin() {
        Preferences p;
        p.begin("chat", true);
        _apiKey = p.getString("key", "");
        _groqKey = p.getString("qkey", "");
        _groq = p.getString("prov", "groq") != "claude";
        p.end();
        _token = String(esp_random(), HEX);
    }

    bool hasKey() const { return (_groq ? _groqKey : _apiKey).length() > 0; }
    bool busy() const { return _state == SENDING; }

    // Todo loop(): sem Sender, avisa; pergunta parada demais, desiste.
    void update(bool pcConnected, unsigned long now) {
        if (_state != SENDING) return;
        if (!_sent && !pcConnected) {
            finish("O chat usa o Peemo Sender: abra o Sender no notebook e conecte ao Peemo.");
        } else if (_sent && now - _sentAt > ANSWER_TIMEOUT_MS) {
            finish("O Sender nao respondeu. Tente de novo.");
        }
    }

    // A linha "CHAT ASK ..." a mandar ao Sender, uma vez por pergunta.
    bool takeOutgoing(String& line) {
        if (_state != SENDING || _sent) return false;
        if (!hasKey()) {
            finish(String("Falta a chave do ") + (_groq ? "Groq" : "Claude") + ". Configure em http://" +
                   WiFi.localIP().toString() + "/chat");
            return false;
        }
        line = String("CHAT ASK ") + (_groq ? "groq " : "claude ") + (_groq ? _groqKey : _apiKey) + " " + _question;
        _sent = true;
        _sentAt = millis();
        _incoming = "";
        return true;
    }

    // Argumentos de um "CHAT ..." vindo do Sender (Protocol.cpp).
    void onLine(const char* args) {
        if (_state != SENDING || !_sent) return;
        if (strncmp(args, "PART ", 5) == 0) {
            if (_incoming.length() < CHAT_ANSWER_LEN) _incoming += args + 5;
        } else if (strcmp(args, "END") == 0) {
            finish(_incoming.length() ? _incoming : String("Erro: resposta vazia."));
        } else if (strncmp(args, "ERR ", 4) == 0) {
            finish(args + 4);
        }
    }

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
                if (valid && key.indexOf(' ') < 0) {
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
            }
            _server->sendHeader("Location", "/chat");
            _server->send(303);
        });
        server.on("/chat/perguntar", HTTP_POST, [this]() {
            if (_server->arg("t") == _token) ask(_server->arg("q"));
            _server->sendHeader("Location", "/chat");
            _server->send(303);
        });
    }

private:
    enum State { IDLE, SENDING, DONE };
    enum View { VIEW_KEYS, VIEW_WAIT, VIEW_ANSWER };
    static constexpr size_t CHAT_INPUT_LEN = 200, CHAT_ANSWER_LEN = 1400;
    static constexpr unsigned long ANSWER_TIMEOUT_MS = 45000;
    static constexpr int KEY_Y = 22, KEY_PITCH = 19, KEY_H = 17, LINES = 8, COLS = 26;
    static constexpr int BTN_Y = 98, BTN_W = 37;
    static constexpr const char* ABC_ROWS[3] = {"qwertyuiop", "asdfghjkl?", "zxcvbnm,.!"};
    static constexpr const char* NUM_ROWS[3] = {"1234567890", "-+=/*():;\"", "@#$%&'_<>?"};

    String _apiKey, _groqKey, _token;
    volatile bool _groq = true;
    WebServer* _server = nullptr;
    String _input, _incoming;
    bool _numbers = false;
    volatile bool _sent = false;
    volatile State _state = IDLE;
    View _view = VIEW_KEYS;
    char _question[CHAT_INPUT_LEN + 1] = "";
    char _answer[CHAT_ANSWER_LEN + 1] = "";
    int _scroll = 0, _lineCount = 0;
    unsigned long _sentAt = 0;

    static int btnX(int i) { return 3 + i * 39; }

    void ask(String q) {
        q.trim();
        q.replace('\n', ' ');
        q.replace('\r', ' ');
        if (!q.length() || _state == SENDING) return;
        strlcpy(_question, q.c_str(), sizeof(_question));
        _view = VIEW_WAIT;
        _sent = false;
        _sentAt = millis();
        _state = SENDING;  // por ultimo: o loop() le _question depois disto
    }

    void finish(const String& answer) {
        String clean = toScreen(answer);
        strlcpy(_answer, clean.c_str(), sizeof(_answer));
        _lineCount = countLines(_answer);
        _incoming = "";
        _state = DONE;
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
               "<h2>Chat do Peemo</h2><p style='color:#777'>As perguntas passam pelo Peemo Sender no notebook: ele precisa "
               "estar aberto e conectado ao Peemo.");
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
                "Crie uma conta gratis em console.groq.com, va em API Keys e crie uma chave (comeca com gsk_).", "gsk_...");
        keyForm(p, false, "Chave do Claude", "Crie em console.anthropic.com (cobrado por pergunta).", "sk-ant-...");
        p += F("<p style='color:#777'>As chaves ficam na placa e vao com cada pergunta para o Peemo Sender pela sua rede "
               "local; o Sender nao as grava. Qualquer pessoa na sua rede Wi-Fi consegue abrir esta pagina.");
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
