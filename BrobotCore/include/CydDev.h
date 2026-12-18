#pragma once

// Atividade das IAs (Claude Code, Cursor) enviada pelo gancho de peemo-mini/,
// sem o Brobot.Sender. Chega por Wi-Fi (GET /ai?s=&k=&t= no servidor web da
// placa) ou por USB (linha "@AI|origem|tipo|texto"). Entra na Personality
// pelas mesmas portas dos comandos do PC. Liga/desliga no botao IA do menu.

#include <Arduino.h>
#include <Preferences.h>
#include "Personality.h"

class CydDev {
public:
    void begin() {
        Preferences p;
        p.begin("cydui", true);
        _enabled = p.getBool("ia", true);
        p.end();
    }

    bool enabled() const { return _enabled; }

    void toggle() {
        _enabled = !_enabled;
        Preferences p;
        p.begin("cydui", false);
        p.putBool("ia", _enabled);
        p.end();
    }

    // Pode ser chamado de outra task; vale o evento mais recente.
    void push(const char* source, const char* kind, const char* text) {
        portENTER_CRITICAL(&_mux);
        strlcpy(_source, source, sizeof(_source));
        strlcpy(_kind, kind, sizeof(_kind));
        strlcpy(_text, text, sizeof(_text));
        _pending = true;
        portEXIT_CRITICAL(&_mux);
    }

    // Consome da USB apenas as linhas que comecam com '@'. Elas nao contam
    // como "PC conectado" (isso desligaria o Wi-Fi).
    void readSerial(Stream& in) {
        if (_length && millis() - _lineAt > 500) _length = 0;  // linha perdida
        while (in.available() > 0 && (_length || in.peek() == '@')) {
            char c = in.read();
            _lineAt = millis();
            if (c == '\n') {
                _line[_length] = '\0';
                _length = 0;
                parse(_line);
            } else if (c != '\r' && _length + 1 < sizeof(_line)) {
                _line[_length++] = c;
            }
        }
    }

    // Ha atividade de IA na tela agora (o LED fica apagado enquanto isso).
    bool showing() const { return _quietFor && millis() - _quietAt < _quietFor; }

    // Chamar todo loop().
    void apply(Personality& personality, unsigned long now) {
        char source[10], kind[8], text[72];
        portENTER_CRITICAL(&_mux);
        bool pending = _pending;
        _pending = false;
        if (pending) {
            strlcpy(source, _source, sizeof(source));
            strlcpy(kind, _kind, sizeof(kind));
            strlcpy(text, _text, sizeof(text));
        }
        portEXIT_CRITICAL(&_mux);

        if (!pending) {
            // Sem o evento de fim (IA fechada no meio), nao fica preso.
            if (_busyAt && now - _busyAt > 180000UL) clear(personality, now);
            return;
        }
        if (!_enabled) return;
        if (!strcmp(kind, "idle")) { clear(personality, now); return; }
        // ocupada: ate o proximo evento; aviso ou fim: enquanto o texto aparece
        _quietAt = millis();
        _quietFor = (!strcmp(kind, "done") || !strcmp(kind, "error") || !strcmp(kind, "ask")) ? 12000UL : 180000UL;

        char message[96];
        snprintf(message, sizeof(message), "%s: %s", source, text);
        if (!strcmp(kind, "ask")) {  // precisa de voce: aviso em tela cheia
            char notify[112];
            snprintf(notify, sizeof(notify), "THINKING %s", message);
            personality.onNotifyCommand(notify, now);
            _busyAt = 0;
            return;
        }
        const char* face = !strcmp(kind, "read") ? "READING" : !strcmp(kind, "work") ? "BUILDING"
                           : !strcmp(kind, "done") ? "FINISHED" : !strcmp(kind, "error") ? "ERROR" : "THINKING";
        personality.onFaceCommand(face, now);
        personality.onMessageCommand(message, now);
        _busyAt = (!strcmp(kind, "done") || !strcmp(kind, "error")) ? 0 : (now | 1);
    }

private:
    portMUX_TYPE _mux = portMUX_INITIALIZER_UNLOCKED;
    bool _enabled = true;
    bool _pending = false;
    char _source[10] = "", _kind[8] = "", _text[72] = "";
    char _line[120];
    size_t _length = 0;
    unsigned long _lineAt = 0;
    unsigned long _busyAt = 0;
    unsigned long _quietAt = 0, _quietFor = 0;

    void clear(Personality& personality, unsigned long now) {
        _busyAt = 0;
        _quietFor = 0;
        personality.onFaceCommand("NEUTRAL", now);
        personality.onMessageCommand("", now);
    }

    // "@AI|origem|tipo|texto"
    void parse(char* line) {
        if (strncmp(line, "@AI|", 4) != 0) return;
        char* source = line + 4;
        char* kind = strchr(source, '|');
        if (!kind) return;
        *kind++ = '\0';
        char* text = strchr(kind, '|');
        if (!text) return;
        *text++ = '\0';
        push(source, kind, text);
    }
};
