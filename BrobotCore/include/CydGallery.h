#pragma once

// Galeria de fotos: guardadas na propria placa (LittleFS, particao "spiffs" do
// esquema huge_app, ~900 KB, cabem ~6) e no cartao SD (pasta /fotos, FAT32).
// O envio e pelo navegador em http://<placa>/fotos: a pagina reduz a foto
// para 320x240 e manda os pixels crus em RGB565 (150 KB); a placa so copia
// linha a linha para a tela, sem decodificar JPEG (falhava nesta placa).
// Os dois sistemas de arquivos so sao montados durante o uso: a memoria deles
// faz falta para o Spotify. O cartao fica no SPI VSPI (display e toque usam
// o HSPI).
//
// Moldura: de tempos em tempos (menu FOTOS > QUADRO) uma foto aparece na tela
// principal por 20 s, com uma moldura de madeira. Um toque fecha.

#include <Arduino.h>
#include <functional>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <SD.h>
#include <SPI.h>
#include <WebServer.h>
#include <WiFi.h>

class CydGallery {
public:
    void begin() {
        _lock = xSemaphoreCreateMutex();
        if (LittleFS.begin(true)) LittleFS.end();  // formata no primeiro uso
        Preferences p;
        p.begin("cydui", true);
        _autoS = p.getInt("fotos", 10);
        _frameMin = p.getInt("moldura", 0);
        _galleryFrame = p.getInt("molgal", 1) != 0;
        p.end();
        _key = String(esp_random(), HEX);
    }

    // --- tela do menu ------------------------------------------------------
    int count() const { return _count; }  // -1 = nenhuma memoria disponivel
    int boardCount() const { return _nBoard; }
    int cardCount() const { return _nCard; }
    bool cardFound() const { return _cardSeen; }
    int autoSeconds() const { return _autoS; }
    int frameMinutes() const { return _frameMin; }
    bool galleryFrame() const { return _galleryFrame; }  // moldura tambem ao ver a galeria

    void toggleGalleryFrame() {
        _galleryFrame = !_galleryFrame;
        save("molgal", _galleryFrame);
    }

    void cycleAuto() {
        _autoS = _autoS == 0 ? 5 : _autoS == 5 ? 10 : _autoS == 10 ? 30 : 0;
        save("fotos", _autoS);
    }

    void cycleFrame() {
        _frameMin = _frameMin == 0 ? 5 : _frameMin == 5 ? 15 : _frameMin == 15 ? 30 : _frameMin == 30 ? 60 : 0;
        _frameNext = 0;
        save("moldura", _frameMin);
    }

    void refresh() {
        // O Spotify pode estar no meio de uma consulta: espera um pouco e, se
        // nao der, fica com a contagem anterior.
        if (!mount(1500)) { if (!_counted) _count = -1; return; }
        _counted = true;
        _nBoard = _board ? scan(LittleFS, -1, nullptr) : 0;
        _nCard = _card ? scan(SD, -1, nullptr) : 0;
        _count = _nBoard + _nCard;
        unmount();
    }

    // --- tela cheia --------------------------------------------------------
    bool viewing() const { return _viewing; }
    bool framed() const { return _viewing && _framed; }

    void open() {
        refresh();
        if (_count <= 0) return;
        _viewing = _dirty = true;
        _framed = false;
        _wasTouched = true;  // o dedo ainda esta no botao VER
        _index = 0;
    }

    void close() {
        if (_viewing) {
            _closed = true;
            if (quietNet) quietNet(false);  // Spotify volta a consultar
        }
        _viewing = _framed = false;
    }

    // Fecha (true) ou libera (false) a conexao do Spotify; true = ja fechada.
    std::function<bool(bool)> quietNet;

    // true uma vez depois de fechar (a tela precisa ser limpa).
    bool takeClosed() {
        bool c = _closed;
        _closed = false;
        return c;
    }

    // Todo loop(). Esquerda volta, direita avanca, meio sai (na moldura,
    // qualquer toque sai). Retorna true enquanto o toque pertence a galeria
    // (inclusive ate soltar o dedo).
    bool update(unsigned long now, bool touched, int x) {
        bool edge = touched && !_wasTouched;
        _wasTouched = touched;
        if (!_viewing) {
            if (!touched) _hold = false;
            return _hold;
        }
        if (edge) {
            if (_framed || (x >= 107 && x <= 213)) { _hold = true; close(); }
            else step(x < 107 ? -1 : 1);
        } else if (_framed) {
            if ((long)(now - _frameUntil) >= 0) close();
        } else if (_autoS && !_dirty && now - _shownAt >= _autoS * 1000UL) {
            step(1);
        }
        return true;
    }

    // Todo loop(). `idle` = tela principal livre (sem menu, aviso ou jogo).
    void updateFrame(unsigned long now, bool idle) {
        if (!_frameMin || _viewing) return;
        unsigned long every = _frameMin * 60000UL;
        if (_frameNext == 0) { _frameNext = now + every; return; }
        if (!idle || (long)(now - _frameNext) < 0) return;
        _frameNext = now + every;
        struct tm t;
        if (getLocalTime(&t, 0) && (t.tm_hour >= 23 || t.tm_hour < 7)) return;  // de noite, nao acende
        refresh();
        if (_count <= 0) return;
        _index = random(_count);
        _viewing = _dirty = _framed = true;
        _frameUntil = now + FRAME_SHOW_MS;
    }

    // Se a foto mudou, chama `row(y, pixels)` para cada linha, ou `fail()`.
    template <class Row, class Fail>
    void draw(unsigned long now, Row row, Fail fail) {
        if (!_viewing || !_dirty || !mount(0)) return;  // ocupado: tenta no proximo loop
        int onBoard = _board ? scan(LittleFS, -1, nullptr) : 0;
        String name, path;
        if (_index < onBoard) {
            if (scan(LittleFS, _index, &name)) path = "/littlefs/fotos/" + name;
        } else if (_card && scan(SD, _index - onBoard, &name)) {
            path = "/sd/fotos/" + name;
        }
        bool ok = path.length() && stream(path, row);
        unmount();
        if (!path.length()) close();
        else if (!ok) fail();
        _dirty = false;
        _shownAt = now;
    }

    // --- pagina web --------------------------------------------------------
    void routes(WebServer& server) {
        _server = &server;
        server.on("/fotos", HTTP_GET, [this]() { page(); });
        server.on("/fotos/ver", HTTP_GET, [this]() {
            String name = _server->arg("n");
            bool card = _server->arg("d") == "sd";
            if (!name.length() || name.indexOf('/') >= 0 || !mount(2000)) { _server->send(404); return; }
            int fd = (card ? _card : _board) ? ::open(((card ? "/sd/fotos/" : "/littlefs/fotos/") + name).c_str(), O_RDONLY) : -1;
            if (fd < 0) { unmount(); _server->send(404); return; }
            _server->setContentLength(PHOTO_BYTES);
            _server->send(200, "application/octet-stream", "");
            static uint8_t chunk[1024];
            for (int n; (n = ::read(fd, chunk, sizeof(chunk))) > 0;) _server->sendContent((const char*)chunk, n);
            ::close(fd);
            unmount();
        });
        server.on("/fotos/apagar", HTTP_POST, [this]() {
            String name = _server->arg("n");
            bool card = _server->arg("d") == "sd";
            if (_server->arg("k") == _key && name.length() && name.indexOf('/') < 0 && mount(2000)) {
                if (card && _card) SD.remove("/fotos/" + name);
                if (!card && _board) LittleFS.remove("/fotos/" + name);
                unmount();
            }
            _server->sendHeader("Location", "/fotos");
            _server->send(303);
        });
        server.on("/fotos/enviar", HTTP_POST,
                  [this]() { _server->send(_uploadOk ? 200 : 500, "text/plain", _uploadOk ? "ok" : "falhou"); },
                  [this]() { upload(); });
    }

private:
    static constexpr int W = 320, H = 240;
    static constexpr size_t PHOTO_BYTES = W * H * 2;
    static constexpr unsigned long FRAME_SHOW_MS = 20000;

    SemaphoreHandle_t _lock = nullptr;
    SPIClass _spi{VSPI};
    bool _board = false, _card = false, _cardSeen = false;
    unsigned long _cardRetryAt = 0;
    bool _counted = false;  // montados agora / cartao visto no ultimo uso
    WebServer* _server = nullptr;
    String _key;
    File _file;
    bool _uploading = false, _uploadOk = false, _uploadCard = false;
    size_t _bytes = 0;
    unsigned _serial = 0;
    int _count = 0, _nBoard = 0, _nCard = 0, _autoS = 10, _frameMin = 0, _index = 0;
    volatile bool _dirty = false;
    bool _galleryFrame = true;
    bool _viewing = false, _framed = false, _closed = false, _wasTouched = false, _hold = false;
    unsigned long _shownAt = 0, _frameNext = 0, _frameUntil = 0;
    String _path;

    static void save(const char* key, int value) {
        Preferences p;
        p.begin("cydui", false);
        p.putInt(key, value);
        p.end();
    }

    void step(int d) {
        _index = (_index + d + _count) % _count;
        _dirty = true;
    }

    // Monta a memoria da placa e, se houver, o cartao. Falso se nenhum.
    bool mount(uint32_t waitMs) {
        unsigned long t0 = millis();
        if (!_lock || !xSemaphoreTake(_lock, pdMS_TO_TICKS(waitMs))) return false;
        // Antes, fecha a conexao do Spotify: sem isso falta memoria para o cartao.
        while (quietNet && !quietNet(true)) {
            if (millis() - t0 >= waitMs) { xSemaphoreGive(_lock); return false; }
            delay(20);
        }
        _board = LittleFS.begin(false);
        if (_board && !LittleFS.exists("/fotos")) LittleFS.mkdir("/fotos");
        unsigned long t1 = millis();
        // Montar o cartao e deixa-lo montado esgotava os arquivos do LittleFS
        // ("Unable to allocate FD"): monta a cada uso. Sem cartao, so tenta de
        // novo em 1 minuto (a tentativa demora).
        if (_cardRetryAt == 0 || (long)(millis() - _cardRetryAt) >= 0) {
            _spi.begin(18, 19, 23, 5);
            _card = SD.begin(5, _spi, 4000000, "/sd", 2);
            if (_card && !SD.exists("/fotos")) SD.mkdir("/fotos");
            if (!_card) {
                SD.end(); _spi.end(); _cardRetryAt = millis() + 60000;
                Serial.printf("FOTOS cartao nao montou, livre=%u maior=%u\n", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
            }
            else _cardRetryAt = 0;
            _cardSeen = _card;
        }
        if (millis() - t0 > 1000) Serial.printf("FOTOS montagem lenta: placa %lu ms, cartao %lu ms\n", t1 - t0, millis() - t1);
        if (!_board && !_card) {
            xSemaphoreGive(_lock);
            return false;
        }
        return true;
    }

    void unmount() {
        if (_card) { SD.end(); _spi.end(); }
        if (_board) LittleFS.end();
        _board = _card = false;
        if (quietNet && !_viewing) quietNet(false);  // vendo fotos: segue fechada
        xSemaphoreGive(_lock);
    }

    static bool isPhoto(File& f) {
        if (f.isDirectory() || f.name()[0] == '.') return false;
        String n = f.name();
        n.toLowerCase();
        return n.endsWith(".rgb");
    }

    // Conta as fotos de /fotos; com `want` >= 0, guarda o nome da foto de
    // numero `want` em `out` e retorna 1 (0 se nao existe).
    static int scan(fs::FS& fs, int want, String* out) {
        File dir = fs.open("/fotos");
        if (!dir) return 0;
        int i = 0;
        for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
            if (!isPhoto(f)) continue;
            if (want >= 0 && i == want) { *out = f.name(); dir.close(); return 1; }
            i++;
        }
        dir.close();
        return want >= 0 ? 0 : i;
    }

    // Moldura de madeira por cima das bordas da foto (linha `y`, em RGB565).
    static void frameRow(int y, uint16_t* line) {
        static const uint16_t DARK = 0x4A02, WOOD = 0x9AE5, GRAIN = 0x8245, LIGHT = 0xCC8A, MAT = 0xF77A, SHADOW = 0x6B4D;
        for (int x = 0; x < W; x++) {
            int d = min(min(x, W - 1 - x), min(y, H - 1 - y));
            if (d > 20) { x = W - 1 - 21; continue; }  // miolo da linha: so a foto
            uint16_t c;
            if (d < 2) c = DARK;
            else if (d < 12) c = ((x * 7 + y * 3) % 11 == 0) ? GRAIN : WOOD;
            else if (d == 12) c = LIGHT;
            else if (d == 13) c = DARK;
            else if (d < 20) c = MAT;
            else c = SHADOW;
            line[x] = c;
        }
    }

    // Copia a foto para a tela linha a linha, por um buffer fixo (ler para a
    // memoria alocada devolvia vazio nesta placa). Usa open/read do sistema.
    template <class Row>
    bool stream(const String& path, Row row) {
        int fd = ::open(path.c_str(), O_RDONLY);
        struct stat st = {};
        bool ok = fd >= 0 && fstat(fd, &st) == 0 && (size_t)st.st_size == PHOTO_BYTES;
        static uint16_t line[W];
        int y = 0;
        for (; ok && y < H; y++) {
            size_t got = 0;
            while (got < sizeof(line)) {
                int n = ::read(fd, (uint8_t*)line + got, sizeof(line) - got);
                if (n <= 0) break;
                got += n;
            }
            if (got != sizeof(line)) { ok = false; break; }
            if (_framed || _galleryFrame) frameRow(y, line);
            row(y, line);
        }
        if (!ok) Serial.printf("FOTOS falhou %s fd=%d tam=%u linha=%d errno=%d\n", path.c_str(), fd, (unsigned)st.st_size, y, errno);
        if (fd >= 0) ::close(fd);
        return ok;
    }

    void upload() {
        HTTPUpload& up = _server->upload();
        if (up.status == UPLOAD_FILE_START) {
            _uploadOk = false;
            _uploadCard = _server->arg("d") == "sd";
            _uploading = _server->arg("k") == _key && mount(3000);
            if (!_uploading) return;
            bool ready = _uploadCard ? _card && SD.totalBytes() - SD.usedBytes() > PHOTO_BYTES * 2
                                     : _board && LittleFS.totalBytes() - LittleFS.usedBytes() > PHOTO_BYTES + 16 * 1024;
            if (!ready) {  // sem cartao ou cheia
                unmount();
                _uploading = false;
                return;
            }
            char path[40];
            snprintf(path, sizeof(path), "/fotos/%lu-%u.rgb", (unsigned long)time(nullptr), ++_serial);
            _file = _uploadCard ? SD.open(path, FILE_WRITE) : LittleFS.open(path, FILE_WRITE);
            _bytes = 0;
            _path = path;
        } else if (!_uploading) {
            return;
        } else if (up.status == UPLOAD_FILE_WRITE) {
            _bytes += up.currentSize;
            if (_file && (_bytes > PHOTO_BYTES || _file.write(up.buf, up.currentSize) != up.currentSize)) discard();
        } else {
            if (up.status == UPLOAD_FILE_END && _file && _bytes == PHOTO_BYTES) {
                _file.close();
                _uploadOk = true;
                Serial.printf("FOTOS recebida no %s\n", _uploadCard ? "cartao" : "placa");
            } else {
                discard();
            }
            _uploading = false;
            unmount();
        }
    }

    void discard() {
        if (!_file) return;
        _file.close();
        if (_uploadCard) SD.remove(_path);
        else LittleFS.remove(_path);
    }

    static String url(const char* s) {
        String o;
        for (; *s; s++) {
            if (isalnum((unsigned char)*s) || strchr("-_.", *s)) o += *s;
            else { char hex[4]; snprintf(hex, sizeof(hex), "%%%02X", (unsigned char)*s); o += hex; }
        }
        return o;
    }

    static String escape(const String& s) {
        String o = s;
        o.replace("&", "&amp;");
        o.replace("<", "&lt;");
        o.replace("\"", "&quot;");
        o.replace("'", "&#39;");
        return o;
    }

    // Lista as fotos de um lugar, com miniatura e botao de apagar.
    int listPage(fs::FS& fs, const char* where) {
        WebServer& s = *_server;
        int n = 0;
        File dir = fs.open("/fotos");
        for (File f = dir ? dir.openNextFile() : File(); f && n < 300; f = dir.openNextFile()) {
            if (!isPhoto(f)) continue;
            n++;
            String name = escape(f.name());
            s.sendContent("<form method=post action=/fotos/apagar onsubmit=\"return confirm('Apagar?')\" style='display:inline-block;margin:4px'>"
                          "<input type=hidden name=k value='" + _key + "'><input type=hidden name=d value=" + where +
                          "><input type=hidden name=n value='" + name + "'><canvas width=320 height=240 style='width:150px;display:block' data-d=" +
                          where + " data-n='" + url(f.name()) + "'></canvas><button>apagar</button></form>");
        }
        if (dir) dir.close();
        if (!n) s.sendContent(F("<p>Nenhuma foto."));
        return n;
    }

    void page() {
        WebServer& s = *_server;
        s.setContentLength(CONTENT_LENGTH_UNKNOWN);
        s.send(200, "text/html; charset=utf-8", "");
        s.sendContent(F("<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
                        "<title>Fotos do Peemo</title><body style='font-family:sans-serif;max-width:480px;margin:auto;padding:12px'>"
                        "<h2>Fotos do Peemo</h2><p><input type=file id=f accept='image/*' multiple>"
                        "<p>Guardar em: <label><input type=radio name=d value=placa checked> placa</label> "
                        "<label><input type=radio name=d value=sd> cartao</label>"
                        "<p><label><input type=checkbox id=c checked> preencher a tela (corta as bordas)</label>"
                        "<p><button onclick=send()>Enviar</button> <span id=m></span><script>"
                        "async function send(){let n=0,l=f.files,w=document.querySelector('input[name=d]:checked').value;"
                        "for(const x of l){m.textContent='Enviando '+(n+1)+' de '+l.length+'...';"
                        "try{const b=await createImageBitmap(x,{imageOrientation:'from-image'});"
                        "const v=document.createElement('canvas');v.width=320;v.height=240;const g=v.getContext('2d');"
                        "g.fillRect(0,0,320,240);const r=(c.checked?Math.max:Math.min)(320/b.width,240/b.height);"
                        "g.drawImage(b,(320-b.width*r)/2,(240-b.height*r)/2,b.width*r,b.height*r);"
                        "const p=g.getImageData(0,0,320,240).data,o=new DataView(new ArrayBuffer(153600));"
                        "for(let i=0;i<76800;i++)o.setUint16(i*2,((p[i*4]&248)<<8)|((p[i*4+1]&252)<<3)|(p[i*4+2]>>3),true);"
                        "const d=new FormData();d.append('f',new Blob([o.buffer]),'f.rgb');"
                        "if(!(await fetch('/fotos/enviar?k='+K+'&d='+w,{method:'POST',body:d})).ok)throw 0;n++}"
                        "catch(e){m.textContent='Falhou em '+x.name+(w=='sd'?' (cartao presente?)':'');return}}location.reload()}"
                        "addEventListener('load',async()=>{for(const v of document.querySelectorAll('canvas[data-n]')){try{"
                        "const b=new DataView(await(await fetch('/fotos/ver?d='+v.dataset.d+'&n='+v.dataset.n)).arrayBuffer()),"
                        "g=v.getContext('2d'),im=g.createImageData(320,240);"
                        "for(let i=0;i<76800;i++){const c=b.getUint16(i*2,true);im.data.set([(c>>8)&248,(c>>3)&252,(c<<3)&248,255],i*4)}"
                        "g.putImageData(im,0,0)}catch(e){}}})</script>"));
        s.sendContent("<script>const K='" + _key + "'</script>");
        if (!mount(2000)) {
            s.sendContent(F("<p style='color:#c00'>Memoria de fotos indisponivel.</p>"));
            s.sendContent("");
            return;
        }
        s.sendContent(F("<h3>Na placa</h3>"));
        _nBoard = 0;
        if (_board) {
            _nBoard = listPage(LittleFS, "placa");
            unsigned freeKb = (LittleFS.totalBytes() - LittleFS.usedBytes()) / 1024;
            s.sendContent("<p>Espaco para mais " + String(freeKb * 1024 / (PHOTO_BYTES + 4096)) + " foto(s).");
        }
        s.sendContent(F("<h3>No cartao</h3>"));
        _nCard = 0;
        if (_card) {
            _nCard = listPage(SD, "sd");
            uint64_t freeB = SD.totalBytes() - SD.usedBytes();
            s.sendContent("<p>Espaco para mais " + String((unsigned)(freeB / (PHOTO_BYTES + 32768))) + " foto(s).");
        } else {
            s.sendContent(F("<p>Cartao nao encontrado (precisa estar em FAT32)."));
        }
        _count = _nBoard + _nCard;
        unmount();
        s.sendContent("");
    }
};
