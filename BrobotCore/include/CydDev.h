#pragma once

// Atividade das IAs (Claude Code, Cursor) enviada pelo gancho de peemo-mini/,
// sem o Brobot.Sender. Chega por Wi-Fi (GET /ai?s=&k=&t=&p= no servidor web da
// placa) ou por USB (linha "@AI|origem|tipo|texto|projeto"; o projeto e opcional,
// ganchos antigos nao mandam). Entra na Personality pelas mesmas portas dos
// comandos do PC; a mensagem mostra "Projeto: texto". As ultimas atividades ficam
// num registro (pagina IA do menu), uma linha viva por projeto enquanto ele
// trabalha e uma linha para cada fala, fim, erro ou pedido. Liga/desliga na pagina IA.

#include <Arduino.h>
#include <Preferences.h>
#include <time.h>
#include "Personality.h"

class CydDev {
public:
    static const int TEXT_CAP = 224;     // bytes (o gancho manda ate 150 letras, com acentos)
    static const int PROJECT_CAP = 24;

    struct LogEntry {
        uint32_t id;                 // nunca 0
        char time[6];                // "HH:MM" ou "--:--"
        char source[8];              // "Claude", "Cursor"
        char project[PROJECT_CAP];   // pasta do projeto ("" = gancho antigo)
        char kind[6];                // think, read, work, say, done, error, ask
        char text[TEXT_CAP];
    };
    static const int LOG_SIZE = 16;
    static const int MESSAGE_MAX_CP = 92;  // cabe nas 3 linhas do balao da Gatinho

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

    // Pode ser chamado de outra task (servidor web). Fila curta: com varios
    // projetos ao mesmo tempo dois avisos podem chegar entre duas voltas do loop.
    void push(const char* source, const char* kind, const char* text, const char* project = "") {
        portENTER_CRITICAL(&_mux);
        if (_qCount == QUEUE) { _qHead = (_qHead + 1) % QUEUE; _qCount--; }  // cheia: perde o mais velho
        Pending& e = _queue[(_qHead + _qCount) % QUEUE];
        strlcpy(e.source, source, sizeof(e.source));
        strlcpy(e.kind, kind, sizeof(e.kind));
        utf8Copy(e.text, text, sizeof(e.text));
        utf8Copy(e.project, project ? project : "", sizeof(e.project));
        _qCount++;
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

    // A IA parou esperando voce ("ask"): LED vermelho em qualquer tela (CydExtras::update)
    // e Biruta surpresa (CydCat::Extras::surprised), ate a mensagem trocar ou 30 s.
    static const unsigned long ALERT_MS = 30000UL;
    bool alerting() const { return _alertAt && millis() - _alertAt < ALERT_MS; }
    void dismissAlert() { _alertAt = 0; }  // o toque na tela troca a mensagem

    // Registro: 0 = mais recente. So mexido no loop() (apply), entao o menu le sem trava.
    int logCount() const { return _logCount; }
    const LogEntry& logEntry(int i) const { return _log[i]; }
    int logFind(uint32_t id) const {
        for (int i = 0; i < _logCount; i++) if (_log[i].id == id) return i;
        return -1;
    }
    void clearLog() { _logCount = 0; }

    // "@SHOT" pela USB: a proxima tela do tema GATINHO sai tambem pela serial (para
    // conferir o desenho no PC sem fotografar a placa; ver cyd/tools/captura.ps1).
    bool takeShotRequest() { bool s = _shot; _shot = false; return s; }

    // "@ART n" pela USB: cenario fixo do tema GATINHO (0 noite, 1 sol, 2 chuva,
    // 3 noite de chuva) para conferir sem esperar a hora/o clima; "@ART -1" volta ao normal.
    int forcedArt() const { return _art; }

    // "@TAP x y" pela USB: um toque de mentira de 150 ms em (x, y) da tela 320x240,
    // para testar o menu e o "Hihi!" pelo PC. Enquanto dura, troca o toque real.
    bool fakeTouch(unsigned long now, bool& touched, int& x, int& y) {
        if (!_tapAt) return false;
        // now pode ser de antes da linha chegar (lido no comeco do loop): compara com sinal
        if ((long)(now - _tapAt) > 150) { _tapAt = 0; return false; }
        touched = true; x = _tapX; y = _tapY;
        return true;
    }

    // Chamar todo loop().
    void apply(Personality& personality, unsigned long now) {
        if (_alertAt && !alerting()) {  // fim do alerta: mostra o que os outros projetos fizeram
            _alertAt = 0;
            if (_held.kind[0] && _enabled) { Pending h = _held; show(personality, h, now); }
            _held.kind[0] = 0;
        }
        Pending e;
        bool pending = false;
        portENTER_CRITICAL(&_mux);
        if (_qCount) {
            e = _queue[_qHead];
            _qHead = (_qHead + 1) % QUEUE;
            _qCount--;
            pending = true;
        }
        portEXIT_CRITICAL(&_mux);

        if (!pending) {
            // Sem o evento de fim (IA fechada no meio), nao fica preso.
            if (_busyAt && now - _busyAt > 180000UL) clear(personality, now);
            return;
        }
        addLog(e);
        if (!_enabled) return;
        // Durante o alerta, os avisos dos outros projetos esperam (o ultimo aparece no fim):
        // senao o proximo "Lendo..." de um deles tiraria o recado da tela.
        if (alerting() && strcmp(e.kind, "ask") &&
            (strcmp(e.source, _askSource) || strcmp(e.project, _askProject))) {
            if (strcmp(e.kind, "idle")) _held = e;
            return;
        }
        show(personality, e, now);
    }

    // Deixa no maximo maxCp letras (UTF-8): corta no fim de uma palavra e poe "...".
    static void shorten(char* s, int maxCp) {
        int cps = 0;
        char* cut = nullptr;   // onde termina a ultima palavra que cabe com o "..."
        for (char* q = s; *q; q++) {
            if (((uint8_t)*q & 0xC0) == 0x80) continue;
            if (cps == maxCp) {
                if (!cut) return;
                while (cut > s && (cut[-1] == ' ' || cut[-1] == ',' || cut[-1] == '.' || cut[-1] == ':' || cut[-1] == ';')) cut--;
                strcpy(cut, "...");
                return;
            }
            if (*q == ' ' && cps <= maxCp - 3) cut = q;
            cps++;
        }
    }

    // Copia no maximo cap-1 bytes sem cortar uma letra acentuada (UTF-8) ao meio.
    static void utf8Copy(char* dst, const char* src, size_t cap) {
        size_t n = strlen(src);
        if (n >= cap) {
            n = cap - 1;
            while (n > 0 && ((uint8_t)src[n] & 0xC0) == 0x80) n--;  // n caiu no meio de uma letra
        }
        memcpy(dst, src, n);
        dst[n] = '\0';
    }

private:
    struct Pending {
        char source[8], kind[6], text[TEXT_CAP], project[PROJECT_CAP];
    };
    static const int QUEUE = 4;

    portMUX_TYPE _mux = portMUX_INITIALIZER_UNLOCKED;
    bool _enabled = true;
    Pending _queue[QUEUE];
    int _qHead = 0, _qCount = 0;
    LogEntry _log[LOG_SIZE];
    int _logCount = 0;
    uint32_t _nextId = 0;
    bool _shot = false;
    unsigned long _tapAt = 0;
    int _art = -1;
    int _tapX = 0, _tapY = 0;
    char _line[300];
    size_t _length = 0;
    unsigned long _lineAt = 0;
    unsigned long _busyAt = 0;
    unsigned long _quietAt = 0, _quietFor = 0;
    unsigned long _alertAt = 0;
    Pending _held = {};  // ultimo aviso de outro projeto durante o alerta (kind "" = nenhum)
    char _askSource[8] = "", _askProject[PROJECT_CAP] = "";

    static bool working(const char* kind) {
        return !strcmp(kind, "think") || !strcmp(kind, "read") || !strcmp(kind, "work");
    }

    // Uma linha viva por projeto enquanto trabalha (pensando/lendo/editando vira uma
    // so, sempre a mais nova); fala, fim, erro e pedido ganham linha propria. Um fim
    // com o mesmo texto da ultima fala so troca o tipo dela (o Cursor manda os dois).
    void addLog(const Pending& e) {
        if (!strcmp(e.kind, "idle") || !e.text[0]) return;
        int at = -1;
        for (int i = 0; i < _logCount; i++) {
            const LogEntry& o = _log[i];
            if (strcmp(o.source, e.source) || strcmp(o.project, e.project)) continue;
            if ((working(o.kind) && working(e.kind)) || !strcmp(o.text, e.text)) at = i;
            break;  // so a linha mais recente do mesmo projeto conta
        }
        uint32_t id;
        if (at >= 0) {
            id = _log[at].id;
            memmove(&_log[1], &_log[0], sizeof(LogEntry) * at);  // sobe para o topo
        } else {
            int keep = _logCount < LOG_SIZE ? _logCount : LOG_SIZE - 1;
            memmove(&_log[1], &_log[0], sizeof(LogEntry) * keep);
            if (_logCount < LOG_SIZE) _logCount++;
            id = ++_nextId;
            if (!id) id = ++_nextId;
        }
        LogEntry& n = _log[0];
        n.id = id;
        struct tm t;
        if (getLocalTime(&t, 0)) snprintf(n.time, sizeof(n.time), "%02d:%02d", t.tm_hour, t.tm_min);
        else strlcpy(n.time, "--:--", sizeof(n.time));
        strlcpy(n.source, e.source, sizeof(n.source));
        strlcpy(n.project, e.project, sizeof(n.project));
        strlcpy(n.kind, e.kind, sizeof(n.kind));
        strlcpy(n.text, e.text, sizeof(n.text));
    }

    // Poe um aviso na tela inicial (rosto e balao).
    void show(Personality& personality, const Pending& e, unsigned long now) {
        const char* kind = e.kind;
        _alertAt = 0;
        _held.kind[0] = 0;
        if (!strcmp(kind, "idle")) { clear(personality, now); return; }
        bool final = !strcmp(kind, "done") || !strcmp(kind, "error");
        // ocupada: ate o proximo evento; aviso ou fim: enquanto o texto aparece
        _quietAt = millis();
        _quietFor = final ? 15000UL : 180000UL;

        // Quem fala: o projeto (varios abertos ao mesmo tempo); sem ele, a IA. O balao
        // mostra as ultimas 3 linhas: uma fala longa termina em "..." para o nome do
        // projeto nao sair da tela (o texto inteiro fica na pagina IA do menu).
        char message[256];  // = Personality::MESSAGE_CAPACITY + 1 (la e privado)
        const char* who = e.project[0] ? e.project : e.source;
        // o pedido do Cursor ja diz o projeto na frase ("Cursor parado no projeto X!")
        if (!strcmp(kind, "ask") && strstr(e.text, who)) strlcpy(message, e.text, sizeof(message));
        else snprintf(message, sizeof(message), "%s: %s", who, e.text);
        shorten(message, MESSAGE_MAX_CP);
        if (!strcmp(kind, "ask")) {
            // precisa de voce: LED vermelho (e, na Gatinho, a Biruta surpresa) por
            // ate 30 s e a mensagem no balao ate a IA voltar a andar (ou 3 min). Nos outros
            // temas vem antes o aviso em tela cheia (10 s), que esconderia a gata.
            _alertAt = millis() | 1;
            strlcpy(_askSource, e.source, sizeof(_askSource));
            strlcpy(_askProject, e.project, sizeof(_askProject));
            personality.onFaceCommand("THINKING", now);
            personality.onMessageCommand(message, now);
            if (personality.currentState().theme != Theme::CAT) {
                char notify[256];
                snprintf(notify, sizeof(notify), "THINKING %s", message);
                personality.onNotifyCommand(notify, now);
            }
            _busyAt = now | 1;
            return;
        }
        // "say" = a IA respondeu algo no meio do trabalho: so fala (cara normal)
        const char* face = !strcmp(kind, "read") ? "READING" : !strcmp(kind, "work") ? "BUILDING"
                           : !strcmp(kind, "done") ? "FINISHED" : !strcmp(kind, "error") ? "ERROR"
                           : !strcmp(kind, "say") ? "NEUTRAL" : "THINKING";
        personality.onFaceCommand(face, now);
        personality.onMessageCommand(message, now);
        _busyAt = final ? 0 : (now | 1);
    }

    void clear(Personality& personality, unsigned long now) {
        _alertAt = 0;
        _busyAt = 0;
        _quietFor = 0;
        personality.onFaceCommand("NEUTRAL", now);
        personality.onMessageCommand("", now);
    }

    // "@AI|origem|tipo|texto" ou "@AI|origem|tipo|texto|projeto"
    void parse(char* line) {
        if (strcmp(line, "@SHOT") == 0) { _shot = true; return; }
        int tx, ty;
        if (sscanf(line, "@TAP %d %d", &tx, &ty) == 2) { _tapX = tx; _tapY = ty; _tapAt = millis() | 1; return; }
        if (sscanf(line, "@ART %d", &tx) == 1) { _art = tx; return; }
        if (strncmp(line, "@AI|", 4) != 0) return;
        char* source = line + 4;
        char* kind = strchr(source, '|');
        if (!kind) return;
        *kind++ = '\0';
        char* text = strchr(kind, '|');
        if (!text) return;
        *text++ = '\0';
        char* project = strchr(text, '|');  // o gancho tira '|' do texto
        if (project) *project++ = '\0';
        push(source, kind, text, project ? project : "");
    }
};
