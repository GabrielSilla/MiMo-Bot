#pragma once

// Pomodoro: 25 min de foco, 5 de pausa e 15 a cada quatro focos. Conta pelo
// millis() mesmo com o menu fechado; o fim de cada fase vira um aviso pela
// mesma porta do NOTIFY do PC, e a fase seguinte so comeca com um toque.

#include <Arduino.h>
#include <Preferences.h>
#include "Personality.h"

class CydFocus {
public:
    static constexpr int ROUNDS = 4;

    // Ajustes (menu FOCO > AJUSTAR), guardados na flash.
    void begin() {
        Preferences p;
        p.begin("cydui", true);
        _focusMin = p.getInt("f_foco", 25);
        _shortMin = p.getInt("f_pausa", 5);
        _longMin = p.getInt("f_longa", 15);
        _auto = p.getInt("f_auto", 0) != 0;
        p.end();
        _left = length();
    }
    int focusMin() const { return _focusMin; }
    int shortMin() const { return _shortMin; }
    int longMin() const { return _longMin; }
    bool autoStart() const { return _auto; }
    void cycleFocus() { static const int V[] = {15, 20, 25, 30, 45, 50}; change(_focusMin, V, 6, "f_foco"); }
    void cycleShort() { static const int V[] = {3, 5, 10}; change(_shortMin, V, 3, "f_pausa"); }
    void cycleLong() { static const int V[] = {10, 15, 20, 30}; change(_longMin, V, 4, "f_longa"); }
    void toggleAuto() { _auto = !_auto; save("f_auto", _auto); }

    bool running() const { return _running; }
    bool onBreak() const { return _break; }
    bool longBreak() const { return _break && longDue(); }
    bool started() const { return _running || _left != length(); }
    bool focusing() const { return _running && !_break; }
    int round() const { return (_break && _done > 0 ? _done - 1 : _done) % ROUNDS + 1; }

    unsigned long remainingMs(unsigned long now) const {
        if (!_running) return _left;
        unsigned long gone = now - _since;
        return gone >= _left ? 0 : _left - gone;
    }

    // "mm:ss", arredondando os segundos para cima.
    void clock(unsigned long now, char* out, size_t n) const {
        unsigned long s = (remainingMs(now) + 999) / 1000;
        snprintf(out, n, "%02lu:%02lu", s / 60, s % 60);
    }

    void startPause(unsigned long now) {
        if (_running) _left = remainingMs(now);
        else _since = now;
        _running = !_running;
    }

    void skip() { next(false); }

    void reset() {
        _running = _break = false;
        _done = 0;
        _left = length();
    }

    // Todo loop(). `allowed` = fora de minigame/STREAM (o aviso espera).
    // Retorna true quando acabou de avisar.
    bool update(Personality& personality, unsigned long now, bool allowed) {
        if (!_running || remainingMs(now) > 0 || !allowed) return false;
        bool wasBreak = _break;
        next(true);
        if (_auto) startPause(now);  // fase seguinte comeca sozinha
        char text[72];
        if (wasBreak) snprintf(text, sizeof(text), "HAPPY Fim da pausa. Bora focar de novo?");
        else snprintf(text, sizeof(text), "HAPPY Foco concluido! Pausa de %lu min.", length() / 60000UL);
        personality.onNotifyCommand(text, now);
        return true;
    }

private:
    bool _running = false;
    bool _break = false;
    int _done = 0;  // focos concluidos
    unsigned long _since = 0;
    unsigned long _left = 25UL * 60 * 1000;

    int _focusMin = 25, _shortMin = 5, _longMin = 15;
    bool _auto = false;

    static void save(const char* key, int value) {
        Preferences p;
        p.begin("cydui", false);
        p.putInt(key, value);
        p.end();
    }

    // Proximo valor da lista; uma fase ainda nao comecada ja assume o novo tempo.
    void change(int& minutes, const int* values, int count, const char* key) {
        bool fresh = !started();
        int i = 0;
        while (i < count && values[i] != minutes) i++;
        minutes = values[(i + 1) % count];
        if (fresh) _left = length();
        save(key, minutes);
    }

    bool longDue() const { return _done > 0 && _done % ROUNDS == 0; }

    unsigned long length() const {
        return (unsigned long)(!_break ? _focusMin : longDue() ? _longMin : _shortMin) * 60 * 1000;
    }

    // `finished` = a fase acabou sozinha; PULAR um foco nao conta.
    void next(bool finished) {
        if (!_break && finished) _done++;
        _break = !_break;
        _running = false;
        _left = length();
    }
};
