#pragma once

// Galeria de fotos guardadas na propria placa (LittleFS, particao "spiffs" do
// esquema huge_app, ~900 KB). O envio e pelo navegador em http://<placa>/fotos
// (a pagina reduz a foto para 320x240 e manda os pixels crus em RGB565, 150 KB:
// a placa so copia linha a linha para a tela, sem decodificar JPEG). O sistema de arquivos
// so e montado durante o uso: a memoria dele faz falta para o Spotify.

#include <Arduino.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <Preferences.h>
#include <LittleFS.h>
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
        p.end();
        _key = String(esp_random(), HEX);
    }

    // --- tela do menu ------------------------------------------------------
    int count() const { return _count; }  // -1 = sem cartao
    int autoSeconds() const { return _autoS; }

    void cycleAuto() {
        _autoS = _autoS == 0 ? 5 : _autoS == 5 ? 10 : _autoS == 10 ? 30 : 0;
        Preferences p;
        p.begin("cydui", false);
        p.putInt("fotos", _autoS);
        p.end();
    }

    void refresh() {
        if (!mount(200)) return;
        _count = 0;
        File dir = LittleFS.open("/fotos");
        for (File f = dir.openNextFile(); f; f = dir.openNextFile())
            if (isPhoto(f)) _count++;
        unmount();
    }

    // --- tela cheia --------------------------------------------------------
    bool viewing() const { return _viewing; }

    void open() {
        refresh();
        if (_count <= 0) return;
        _viewing = _dirty = true;
        _wasTouched = true;  // o dedo ainda esta no botao VER
        _index = 0;
    }

    void close() {
        if (_viewing) _closed = true;
        _viewing = false;
    }

    // true uma vez depois de fechar (a tela precisa ser limpa).
    bool takeClosed() {
        bool c = _closed;
        _closed = false;
        return c;
    }

    // Todo loop(). Esquerda volta, direita avanca, meio sai. Retorna true
    // enquanto o toque pertence a galeria (inclusive ate soltar o dedo).
    bool update(unsigned long now, bool touched, int x) {
        bool edge = touched && !_wasTouched;
        _wasTouched = touched;
        if (!_viewing) {
            if (!touched) _hold = false;
            return _hold;
        }
        if (edge) {
            if (x < 107) step(-1);
            else if (x > 213) step(1);
            else { _hold = true; close(); }
        } else if (_autoS && !_dirty && now - _shownAt >= _autoS * 1000UL) {
            step(1);
        }
        return true;
    }

    // Se a foto mudou, chama `row(y, pixels)` para cada linha, ou `fail()`.
    template <class Row, class Fail>
    void draw(unsigned long now, Row row, Fail fail) {
        if (!_viewing || !_dirty || !mount(0)) return;  // cartao ocupado: tenta no proximo loop
        File dir = LittleFS.open("/fotos");
        int i = 0;
        String path;
        for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
            if (!isPhoto(f)) continue;
            if (i++ == _index) { path = String("/fotos/") + f.name(); break; }
        }
        dir.close();
        bool ok = path.length() && stream(path, row);
        unmount();
        if (!path.length()) _viewing = false, _closed = true;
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
            if (!name.length() || name.indexOf('/') >= 0 || !mount(2000)) { _server->send(404); return; }
            int fd = ::open(("/littlefs/fotos/" + name).c_str(), O_RDONLY);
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
            if (_server->arg("k") == _key && name.length() && name.indexOf('/') < 0 && mount(2000)) {
                LittleFS.remove("/fotos/" + name);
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

    SemaphoreHandle_t _lock = nullptr;
    WebServer* _server = nullptr;
    String _key;
    File _file;
    bool _uploading = false, _uploadOk = false;
    size_t _bytes = 0;
    unsigned _serial = 0;
    int _count = 0, _autoS = 10, _index = 0;
    volatile bool _dirty = false;
    bool _viewing = false, _closed = false, _wasTouched = false, _hold = false;
    unsigned long _shownAt = 0;

    void step(int d) {
        _index = (_index + d + _count) % _count;
        _dirty = true;
    }

    bool mount(uint32_t waitMs) {
        if (!_lock || !xSemaphoreTake(_lock, pdMS_TO_TICKS(waitMs))) return false;
        if (!LittleFS.begin(false)) {
            _count = -1;
            xSemaphoreGive(_lock);
            return false;
        }
        if (!LittleFS.exists("/fotos")) LittleFS.mkdir("/fotos");
        return true;
    }

    void unmount() {
        LittleFS.end();
        xSemaphoreGive(_lock);
    }

    // Copia a foto para a tela linha a linha, por um buffer fixo (ler para a
    // memoria alocada devolvia vazio nesta placa). Usa open/read do sistema.
    template <class Row>
    bool stream(const String& path, Row row) {
        int fd = ::open((String("/littlefs") + path).c_str(), O_RDONLY);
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
            row(y, line);
        }
        if (!ok) Serial.printf("FOTOS falhou %s fd=%d tam=%u linha=%d errno=%d\n", path.c_str(), fd, (unsigned)st.st_size, y, errno);
        if (fd >= 0) ::close(fd);
        return ok;
    }

    static bool isPhoto(File& f) {
        if (f.isDirectory() || f.name()[0] == '.') return false;
        String n = f.name();
        n.toLowerCase();
        return n.endsWith(".rgb");
    }

    void upload() {
        HTTPUpload& up = _server->upload();
        if (up.status == UPLOAD_FILE_START) {
            _uploadOk = false;
            _uploading = _server->arg("k") == _key && mount(3000);
            if (!_uploading) return;
            if (LittleFS.totalBytes() - LittleFS.usedBytes() < PHOTO_BYTES + 16 * 1024) {  // cheia
                unmount();
                _uploading = false;
                return;
            }
            char path[40];
            snprintf(path, sizeof(path), "/fotos/%lu-%u.rgb", (unsigned long)time(nullptr), ++_serial);
            _file = LittleFS.open(path, FILE_WRITE);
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
                Serial.printf("FOTOS recebida %u bytes\n", (unsigned)_bytes);
            } else {
                discard();
            }
            _uploading = false;
            unmount();
        }
    }

    String _path;

    void discard() {
        if (!_file) return;
        _file.close();
        LittleFS.remove(_path);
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

    void page() {
        WebServer& s = *_server;
        s.setContentLength(CONTENT_LENGTH_UNKNOWN);
        s.send(200, "text/html; charset=utf-8", "");
        s.sendContent(F("<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
                        "<title>Fotos do Peemo</title><body style='font-family:sans-serif;max-width:420px;margin:auto;padding:12px'>"
                        "<h2>Fotos do Peemo</h2><p><input type=file id=f accept='image/*' multiple>"
                        "<p><label><input type=checkbox id=c checked> preencher a tela (corta as bordas)</label>"
                        "<p><button onclick=send()>Enviar</button> <span id=m></span><script>"
                        "async function send(){let n=0,l=f.files;for(const x of l){m.textContent='Enviando '+(n+1)+' de '+l.length+'...';"
                        "try{const b=await createImageBitmap(x,{imageOrientation:'from-image'});"
                        "const v=document.createElement('canvas');v.width=320;v.height=240;const g=v.getContext('2d');"
                        "g.fillRect(0,0,320,240);const r=(c.checked?Math.max:Math.min)(320/b.width,240/b.height);"
                        "g.drawImage(b,(320-b.width*r)/2,(240-b.height*r)/2,b.width*r,b.height*r);"
                        "const p=g.getImageData(0,0,320,240).data,o=new DataView(new ArrayBuffer(153600));"
                        "if(!(await fetch('/fotos/enviar?k='+K,{method:'POST',body:d})).ok)throw 0;n++}"
                        "catch(e){m.textContent='Falhou em '+x.name;return}}location.reload()}"));
        s.sendContent("<script>const K='" + _key + "'</script>");
        if (!mount(2000)) {
            s.sendContent(F("<p style='color:#c00'>Memoria de fotos indisponivel.</p>"));
        } else {
            s.sendContent(F("<h3>Na placa</h3>"));
            int n = 0;
            File dir = LittleFS.open("/fotos");
            for (File f = dir.openNextFile(); f && n < 200; f = dir.openNextFile()) {
                if (!isPhoto(f)) continue;
                n++;
                String name = escape(f.name());
                s.sendContent("<form method=post action=/fotos/apagar onsubmit=\"return confirm('Apagar?')\">"
                              "<input type=hidden name=k value='" + _key + "'><input type=hidden name=n value='" + name + "'>" +
                              "<canvas width=320 height=240 style='width:160px' data-n='" + url(f.name()) + "'></canvas><br>" + name +
                              " <button>apagar</button></form>");
            }
            dir.close();
            _count = n;
            unsigned freeKb = (LittleFS.totalBytes() - LittleFS.usedBytes()) / 1024;
            unmount();
            s.sendContent("<p>Espaco para mais " + String(freeKb * 1024 / (PHOTO_BYTES + 4096)) + " foto(s).");
            if (!n) s.sendContent(F("<p>Nenhuma foto ainda."));
        }
        s.sendContent("");
    }
};
