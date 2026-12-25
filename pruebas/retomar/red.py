#!/usr/bin/env python3
"""enVivoDesde de verdad (curl, dos hilos) contra un servidor local que corta,
da errores, ignora el trozo pedido o cambia el archivo. Saca las funciones de
source/download.cpp y las compila con zip_vivo.cpp en la computadora."""
import http.server, os, re, socketserver, subprocess, sys, tempfile, threading, random, shutil
A = os.path.dirname(os.path.abspath(__file__)); R = A + '/../..'
T = os.path.join(os.environ.get('TMPDIR', '/tmp'), 'oqb-retomar')
s = open(R + '/source/download.cpp', encoding='utf8').read()
def entre(a, b, desde=0):
    i = s.index(a, desde); return s[i:s.index(b, i)]
def fun(n): return re.search(r'\n        (?:static )?size_t ' + n + r'\(.*?\n        \}\n', s, re.S).group(0)
piezas = ['namespace download { namespace {\nstd::chrono::steady_clock::time_point time_old; double dlold; void anotar(CURL*, CURLcode) {}\n',
          entre('        int download_progress(', '        struct MemoryStruct\n'),
          entre('        constexpr long CONNECT_TIMEOUT_S', '        void setTimeouts('), re.search(r'        void setTimeouts\(.*?\n        \}\n', s, re.S).group(0),
          fun('alTexto'), fun('cabecera'), '}\nvoid protegerSockets(CURL*) {}\nnamespace {\n', s[s.index('        struct Vivo {'):]]
cpp = f'''#include <switch.h>
#include <curl/curl.h>
#include <cstring>
#include <mutex>
#include <filesystem>
#include <fstream>
#include <iostream>
#include "actividad.hpp"
#include "constants.hpp"
#include "download.hpp"
#include "fs.hpp"
#include "progress_event.hpp"
#include "relevo.hpp"
#include "zip_vivo.hpp"
using s32 = int; constexpr int CUR_THREAD_HANDLE = 0; constexpr const char API_AGENT[] = "prueba";
inline Result svcGetThreadCoreMask(s32*, u64*, int) {{ return 1; }} inline Result svcSetThreadCoreMask(int, int, u64) {{ return 1; }}
''' + ''.join(piezas) + '''
namespace actividad { void paso(const std::string& t) { std::cout << "- " << t << "\\n"; } void detalle(const std::string&) {} std::string texto(const char* c, const std::string&) { return c; } std::string nombre(const std::string& r) { return r; } }
namespace fs { void createTree(std::string p) { const auto b = p.rfind('/'); if (b != std::string::npos) std::filesystem::create_directories(p.substr(0, b)); }
FILE* abrirParaEscribir(const std::string& p, std::uint64_t) { return std::fopen(p.c_str(), "wb"); } Result getFreeStorageSD(s64& l) { l = 1ll << 40; return 0; } }
int main(int, char** v) { std::filesystem::create_directories("sd"); std::filesystem::create_directories("cfg"); const auto i = zipvivo::leerIndice(v[1]); if (!i.apto) { std::cout << "no apto " << i.motivo << " " << i.sinRed << "\\n"; return 1; }
  const long c = zipvivo::instalar(v[1], i, "cfg/punto"); std::cout << "da " << c << " y dice " << std::uint64_t(ProgressEvent::instance().getNow()) << "\\n"; }
'''
os.makedirs(T, exist_ok=True)
if not os.path.exists(T + '/mezcla.zip'): subprocess.run([sys.executable, A + '/zips.py', T], check=True)
open(T + '/red.cpp', 'w').write(cpp)
subprocess.run(['g++', '-std=c++17', '-O1', '-g', '-fsanitize=address', '-DZIPVIVO_CADA_MS=5', '-I' + A + '/falso', '-idirafter', R + '/include', T + '/red.cpp', R + '/source/zip_vivo.cpp', '-lcurl', '-lz', '-o', T + '/red'], check=True)
D = open(T + '/gigante-comprimido.zip', 'rb').read(); N = len(D); B = T + '/gigante-comprimido'
class H(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *a): pass
    def do_GET(self):
        sv = self.server; m = re.match(r'bytes=(\d+)-(\d+)', self.headers.get('Range', '')); a, b = map(int, m.groups()); b = min(b, N - 1); grande = b == N - 1 and b - a > 70000
        modo = ''
        if grande:
            sv.pedidos.append(a); modo = sv.modos.pop(0) if sv.modos else ''
        if modo.isdigit(): self.send_response(int(modo)); self.send_header('Content-Length', '5'); self.end_headers(); self.wfile.write(b'error'); return
        if modo == 'entero': self.send_response(200); self.send_header('Content-Length', str(N)); self.end_headers(); self.wfile.write(D); return
        self.send_response(206); self.send_header('Content-Range', f'bytes {a}-{b}/{N + 7 if modo == "otro" else N}'); self.send_header('Content-Length', str(b - a + 1)); self.end_headers()
        if modo == 'corta': self.wfile.write(D[a:a + (b - a) // 3]); self.close_connection = True; return
        if modo == 'nada': self.close_connection = True; return
        self.wfile.write(D[a:b + 1])
class S(socketserver.ThreadingMixIn, http.server.HTTPServer): daemon_threads = True; handle_error = lambda *a: None  # el cliente corta a proposito
mal = 0
def caso(nombre, modos, espera, minimo):
    global mal
    sv = S(('127.0.0.1', 0), H); sv.modos = list(modos); sv.pedidos = []; threading.Thread(target=sv.serve_forever, daemon=True).start()
    c = tempfile.mkdtemp(dir=T); r = subprocess.run([T + '/red', f'http://127.0.0.1:{sv.server_port}/x.zip'], cwd=c, capture_output=True, text=True, errors='replace'); sv.shutdown()
    ok = f'da {espera} ' in r.stdout and len(sv.pedidos) == minimo and 'ERROR' not in r.stderr and sv.pedidos == sorted(sv.pedidos)
    if espera == 200: ok = ok and subprocess.run(['diff', '-r', B, c + '/sd']).returncode == 0 and not os.path.exists(c + '/cfg/punto') and f'dice {N}' in r.stdout
    print('bien' if ok else 'MAL ', nombre, [f'{100 * p / N:.0f}%' for p in sv.pedidos]); mal += not ok
    if not ok: print(r.stdout[-600:], r.stderr[-900:])
    shutil.rmtree(c)
caso('de corrido', [], 200, 1)
caso('se corta tres veces', ['corta'] * 3, 200, 4)
caso('corta, 503, 502, sin nada, 429 y sigue', ['corta', '503', '502', 'nada', '429'], 200, 6)
caso('404 a la mitad', ['corta', '404'], 404, 2)
caso('da el archivo entero en vez del trozo', ['corta', 'entero'], 601, 2)
caso('cambio el archivo', ['corta', 'otro'], 601, 2)
sys.exit(mal != 0)
