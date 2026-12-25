#include "zip_vivo.hpp"

#include <chrono>
#include <switch.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <set>

#include "actividad.hpp"
#include "constants.hpp"
#include "download.hpp"
#include "fs.hpp"
#include "progress_event.hpp"

namespace zipvivo {

    namespace {

        std::uint16_t u16(const std::string& s, size_t i)
        {
            std::uint16_t v;
            std::memcpy(&v, s.data() + i, 2);
            return v;
        }
        std::uint32_t u32(const std::string& s, size_t i)
        {
            std::uint32_t v;
            std::memcpy(&v, s.data() + i, 4);
            return v;
        }
        std::uint64_t u64(const std::string& s, size_t i)
        {
            std::uint64_t v;
            std::memcpy(&v, s.data() + i, 8);
            return v;
        }

        std::string minusculas(std::string s)
        {
            for (auto& c : s) c = std::tolower(static_cast<unsigned char>(c));
            return s;
        }

        // Lo mismo que extract::detectWrapperDir, pero con los nombres ya leidos.
        std::string envoltorio(const std::vector<std::string>& nombres)
        {
            static const std::set<std::string> raizSd = {
                "atmosphere", "bootloader", "switch", "config", "Nintendo", "emuMMC",
                "sept", "warmboot_mariko", "payloads", "themes", "games", "ReiNX", "sxos",
            };
            std::string candidato;
            bool traeRaizSd = false;  // ver extract::detectWrapperDir
            for (const auto& n : nombres) {
                const auto barra = n.find('/');
                if (barra == std::string::npos || barra == 0) return "";
                const std::string arriba = n.substr(0, barra);
                if (candidato.empty()) candidato = arriba;
                else if (candidato != arriba) return "";
                const auto barra2 = n.find('/', barra + 1);
                if (barra2 != std::string::npos && raizSd.count(n.substr(barra + 1, barra2 - barra - 1))) traeRaizSd = true;
            }
            if (candidato.empty() || raizSd.count(candidato) || !traeRaizSd) return "";
            return candidato + "/";
        }

        constexpr size_t BLOQUE = 512 * 1024;

        /* ---- El punto guardado (7.3.0) ----
           En que archivo iba y, si quedo adentro de uno, cuanto se habia escrito
           y su CRC. Uno comprimido solo se puede retomar entre dos bloques de
           deflate: hacen falta los bits que sobraron del ultimo byte y los
           ultimos 32 KB que salieron (como hace zran.c, de zlib). */
        constexpr std::uint64_t MARCA = 0x31304F544E555051ull;  // "QPUNTO01"
        constexpr size_t VENTANA = 32768;

        struct Punto {
            std::uint64_t marca = MARCA;
            std::uint64_t huella = 0, total = 0;  // de que zip es
            std::uint64_t k = 0, pos = 0;         // archivo y byte del zip por el que sigue
            std::uint64_t escritos = 0, restante = 0;
            std::uint64_t antes = 0;              // hasta aqui ya estaba asegurado en el punto anterior...
            std::uint64_t enSd = 0;
            std::uint32_t crc = 0, crcAntes = 0;  // ...con este CRC
            std::uint32_t dentro = 0, bits = 0, byte = 0, ventana = 0;
        };

        std::uint64_t huellaDe(const std::vector<Entrada>& entradas)
        {
            std::uint64_t h = 1469598103934665603ull;
            const auto mas = [&h](const void* d, size_t n) {
                for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const std::uint8_t*>(d)[i]) * 1099511628211ull;
            };
            for (const auto& e : entradas) {
                mas(e.nombre.c_str(), e.nombre.size() + 1);
                for (const std::uint64_t v : {(std::uint64_t)e.metodo, e.comprimido, e.descomprimido, e.posicion, (std::uint64_t)e.crc}) mas(&v, sizeof(v));
            }
            return h;
        }

        // Lo escrito llega de verdad a la SD, aunque se apague la consola.
        bool asegurar(FILE* f) { return std::fflush(f) == 0 && fsync(fileno(f)) == 0; }

        bool leerPuntoDe(const std::string& ruta, Punto& p, std::vector<std::uint8_t>& ventana)
        {
            FILE* f = std::fopen(ruta.c_str(), "rb");
            if (!f) return false;
            std::uint32_t suma = 0;
            bool bien = std::fread(&p, 1, sizeof(p), f) == sizeof(p) && p.marca == MARCA && p.ventana <= VENTANA && p.bits < 8;
            if (bien) {
                ventana.resize(p.ventana);
                bien = std::fread(ventana.data(), 1, ventana.size(), f) == ventana.size() && std::fread(&suma, 1, 4, f) == 4;
            }
            std::fclose(f);
            if (!bien) return false;
            uLong c = crc32(0L, reinterpret_cast<const Bytef*>(&p), sizeof(p));
            if (!ventana.empty()) c = crc32(c, ventana.data(), ventana.size());
            return c == suma;
        }
        bool leerPunto(const std::string& ruta, Punto& p, std::vector<std::uint8_t>& ventana)
        {
            // El .nuevo completo queda solo si se apago justo entre los dos pasos.
            return !ruta.empty() && (leerPuntoDe(ruta, p, ventana) || leerPuntoDe(ruta + ".nuevo", p, ventana));
        }
        bool escribirPunto(const std::string& ruta, const Punto& p, const std::vector<std::uint8_t>& ventana)
        {
            const std::string nuevo = ruta + ".nuevo";
            FILE* f = std::fopen(nuevo.c_str(), "wb");
            if (!f) return false;
            uLong c = crc32(0L, reinterpret_cast<const Bytef*>(&p), sizeof(p));
            if (!ventana.empty()) c = crc32(c, ventana.data(), ventana.size());
            const std::uint32_t suma = c;
            bool bien = std::fwrite(&p, 1, sizeof(p), f) == sizeof(p) && std::fwrite(ventana.data(), 1, ventana.size(), f) == ventana.size() &&
                        std::fwrite(&suma, 1, 4, f) == 4 && asegurar(f);
            bien = std::fclose(f) == 0 && bien;
            if (!bien) {
                std::remove(nuevo.c_str());
                return false;
            }
            std::remove(ruta.c_str());
            return std::rename(nuevo.c_str(), ruta.c_str()) == 0;
        }

        /* El CRC de un pedazo de un archivo, siguiendo desde `crc`. False si no
           se puede leer entero. */
        bool crcDe(const std::string& ruta, std::uint64_t desde, std::uint64_t hasta, std::uint32_t& crc, const std::function<bool(size_t)>& avanza)
        {
            FILE* f = std::fopen(ruta.c_str(), "rb");
            if (!f) return false;
            std::vector<std::uint8_t> b(BLOQUE);
            bool bien = std::fseek(f, static_cast<long>(desde), SEEK_SET) == 0;
            while (bien && desde < hasta) {
                const size_t t = std::min<std::uint64_t>(b.size(), hasta - desde);
                bien = std::fread(b.data(), 1, t, f) == t && avanza(t);
                crc = crc32(crc, b.data(), t);
                desde += t;
            }
            std::fclose(f);
            return bien;
        }

#ifndef ZIPVIVO_CADA_MS
#define ZIPVIVO_CADA_MS 15000
#endif
        constexpr auto CADA = std::chrono::milliseconds(ZIPVIVO_CADA_MS);  // la prueba de PC lo acorta

        // El estado de la descarga: en que archivo va y que parte de el.
        class Escritor
        {
        public:
            explicit Escritor(const std::vector<Entrada>& e) : entradas(e), salida(BLOQUE), ioBuf(BLOQUE) {}

            // Desde ahora va dejando en `ruta` hasta donde llego.
            void guardarEn(const std::string& ruta, std::uint64_t huella, std::uint64_t total)
            {
                this->rutaPunto = ruta;
                this->base.huella = huella;
                this->base.total = total;
                this->ultimoPunto = std::chrono::steady_clock::now();
            }

            // El byte del zip que sigue.
            std::uint64_t posicion() const { return this->pos; }

            // Sigue desde un punto ya revisado. False: ese archivo no se deja abrir.
            bool retomar(const Punto& p, const std::vector<std::uint8_t>& ventana)
            {
                this->k = p.k;
                this->pos = p.k < this->entradas.size() ? this->entradas[p.k].posicion : p.pos;
                this->enSdAntes = 0;
                for (size_t i = 0; i < this->k && i < this->entradas.size(); ++i) this->enSdAntes += this->entradas[i].descomprimido;
                if (!p.dentro || p.k >= this->entradas.size()) return true;
                const Entrada& e = this->entradas[p.k];
                this->out = std::fopen((std::string(ROOT_PATH) + e.nombre).c_str(), "r+b");
                if (!this->out) return false;
                setvbuf(this->out, this->ioBuf.data(), _IOFBF, this->ioBuf.size());
                bool bien = std::fseek(this->out, static_cast<long>(p.escritos), SEEK_SET) == 0;
                if (bien && e.metodo == 8) {
                    this->z = {};
                    bien = inflateInit2(&this->z, -MAX_WBITS) == Z_OK;
                    this->inflando = bien;
                    if (bien && p.bits) bien = inflatePrime(&this->z, p.bits, p.byte >> (8 - p.bits)) == Z_OK;
                    if (bien && !ventana.empty()) bien = inflateSetDictionary(&this->z, ventana.data(), ventana.size()) == Z_OK;
                }
                if (!bien) {
                    this->cerrar();
                    return false;
                }
                this->pos = p.pos;
                this->crc = p.crc;
                this->escritos = p.escritos;
                this->restante = p.restante;
                this->ultimoByte = p.byte;
                this->asegurado = p.escritos;
                this->crcAsegurado = p.crc;
                this->dentroGuardado = true;
                this->estado = Estado::Datos;
                return true;
            }

            /* Se corto: deja guardado lo mas adelante que se pueda. Adentro de uno
               comprimido vale el ultimo punto entre dos bloques, si lo hay. */
            void guardarAlCortar()
            {
                if (this->rutaPunto.empty() || this->codigo == STATUS_EXTRACT_FAILED) return;
                const bool dentro = this->estado == Estado::Datos && this->k < this->entradas.size() && !this->codigo;
                if (dentro && this->entradas[this->k].metodo == 0 && this->out) this->guardar(this->pos, this->restante, true);
                else if (!dentro || !this->dentroGuardado) this->guardarInicio();
            }

            /* El archivo por el que va llego mal: se baja otra vez, solo ese. */
            void rehacer()
            {
                this->cerrar();
                this->codigo = 0;
                this->estado = Estado::Saltar;
                if (this->k < this->entradas.size()) this->pos = this->entradas[this->k].posicion;
                this->guardarInicio();
            }
            size_t archivo() const { return this->k; }
            ~Escritor()
            {
                this->cerrar();
            }

            bool recibir(const std::uint8_t* datos, size_t n)
            {
                while (n > 0) {
                    if (this->k >= this->entradas.size()) {
                        // El indice del final: ya no hace falta.
                        this->pos += n;
                        return true;
                    }
                    const Entrada& e = this->entradas[this->k];
                    switch (this->estado) {
                        case Estado::Saltar: {
                            if (this->pos > e.posicion) return this->falla(STATUS_CORRUPT_ARCHIVE);
                            const std::uint64_t falta = e.posicion - this->pos;
                            const size_t t = std::min<std::uint64_t>(falta, n);
                            this->avanzar(datos, n, t);
                            if (this->pos == e.posicion) {
                                this->estado = Estado::Cabecera;
                                this->cabecera.clear();
                            }
                            break;
                        }
                        case Estado::Cabecera: {
                            const size_t t = std::min<size_t>(30 - this->cabecera.size(), n);
                            this->cabecera.append(reinterpret_cast<const char*>(datos), t);
                            this->avanzar(datos, n, t);
                            if (this->cabecera.size() == 30) {
                                if (u32(this->cabecera, 0) != 0x04034b50) return this->falla(STATUS_CORRUPT_ARCHIVE);
                                this->saltarCabecera = u16(this->cabecera, 26) + u16(this->cabecera, 28);
                                this->estado = Estado::Nombre;
                            }
                            break;
                        }
                        case Estado::Nombre: {
                            const size_t t = std::min<std::uint64_t>(this->saltarCabecera, n);
                            this->saltarCabecera -= t;
                            this->avanzar(datos, n, t);
                            if (this->saltarCabecera == 0 && !this->abrir(e)) return false;
                            break;
                        }
                        case Estado::Datos: {
                            const size_t t = std::min<std::uint64_t>(this->restante, n);
                            if (!this->escribir(e, datos, t)) return false;
                            this->restante -= t;
                            this->avanzar(datos, n, t);
                            if (this->restante == 0 && !this->terminar(e)) return false;
                            break;
                        }
                    }
                }
                return true;
            }

            bool completo() const { return this->k >= this->entradas.size(); }
            long error() const { return this->codigo; }
            // Segundos escribiendo en la SD, sin contar descomprimir.
            double segundosSd() const { return this->enSd; }

        private:
            enum class Estado { Saltar, Cabecera, Nombre, Datos };
            const std::vector<Entrada>& entradas;
            size_t k = 0;
            std::uint64_t pos = 0, saltarCabecera = 0, restante = 0, escritos = 0;
            Estado estado = Estado::Saltar;
            std::string cabecera;
            FILE* out = nullptr;
            bool inflando = false;
            z_stream z{};
            uLong crc = 0;
            std::vector<std::uint8_t> salida;
            std::vector<char> ioBuf;
            long codigo = 0;
            double enSd = 0;

            std::string rutaPunto;
            Punto base;
            std::chrono::steady_clock::time_point ultimoPunto{};
            std::uint8_t ultimoByte = 0;
            std::uint64_t asegurado = 0, enSdAntes = 0;
            std::uint32_t crcAsegurado = 0;
            bool dentroGuardado = false;  // el punto guardado es de adentro de este archivo

            bool toca() const { return !this->rutaPunto.empty() && std::chrono::steady_clock::now() - this->ultimoPunto >= CADA; }

            void guardar(std::uint64_t desde, std::uint64_t falta, bool dentro)
            {
                this->ultimoPunto = std::chrono::steady_clock::now();
                Punto p = this->base;
                std::vector<std::uint8_t> ventana;
                p.k = this->k;
                p.pos = desde;
                p.enSd = this->enSdAntes;
                if (dentro) {
                    if (!this->out || !asegurar(this->out)) return;  // queda el punto de antes
                    const Entrada& e = this->entradas[this->k];
                    p.dentro = 1;
                    p.escritos = this->escritos;
                    p.restante = falta;
                    p.crc = this->crc;
                    p.antes = this->asegurado;
                    p.crcAntes = this->crcAsegurado;
                    // Los de mas de 4 GB se reservan enteros al empezar.
                    p.enSd += e.descomprimido < 0xFFFFFFFFull ? this->escritos : e.descomprimido;
                    if (this->inflando) {
                        p.bits = this->z.data_type & 7;
                        p.byte = this->ultimoByte;
                        ventana.resize(VENTANA);
                        uInt largo = 0;
                        if (inflateGetDictionary(&this->z, ventana.data(), &largo) != Z_OK) return;
                        ventana.resize(largo);
                        p.ventana = largo;
                    }
                }
                if (!escribirPunto(this->rutaPunto, p, ventana)) return;
                this->dentroGuardado = dentro;
                if (dentro) {
                    this->asegurado = this->escritos;
                    this->crcAsegurado = this->crc;
                }
            }

            void guardarInicio()
            {
                if (this->rutaPunto.empty()) return;
                this->guardar(this->k < this->entradas.size() ? this->entradas[this->k].posicion : this->pos, 0, false);
            }

            void avanzar(const std::uint8_t*& datos, size_t& n, size_t t)
            {
                datos += t;
                n -= t;
                this->pos += t;
            }

            bool falla(long c)
            {
                this->codigo = c;
                this->cerrar();
                return false;
            }

            void cerrar()
            {
                if (this->inflando) inflateEnd(&this->z);
                this->inflando = false;
                if (this->out) fclose(this->out);
                this->out = nullptr;
            }

            bool abrir(const Entrada& e)
            {
                this->crc = crc32(0L, Z_NULL, 0);
                this->escritos = 0;
                this->asegurado = 0;
                this->crcAsegurado = this->crc;
                this->dentroGuardado = false;
                this->restante = e.comprimido;
                const std::string ruta = std::string(ROOT_PATH) + e.nombre;
                if (!e.nombre.empty() && e.nombre.back() == '/') {
                    fs::createTree(ruta);
                }
                else if (!e.nombre.empty()) {
                    fs::createTree(ruta);
                    actividad::detalle(actividad::texto("copiando", ruta));
                    this->out = fs::abrirParaEscribir(ruta, e.descomprimido);
                    if (!this->out) return this->falla(STATUS_EXTRACT_FAILED);
                    setvbuf(this->out, this->ioBuf.data(), _IOFBF, this->ioBuf.size());
                }
                if (e.metodo == 8) {
                    this->z = {};
                    if (inflateInit2(&this->z, -MAX_WBITS) != Z_OK) return this->falla(STATUS_EXTRACT_FAILED);
                    this->inflando = true;
                }
                this->estado = Estado::Datos;
                return this->restante > 0 || this->terminar(e);
            }

            bool volcar(const std::uint8_t* d, size_t t)
            {
                this->crc = crc32(this->crc, d, t);
                this->escritos += t;
                if (!this->out) return true;
                const auto antes = std::chrono::steady_clock::now();
                const bool bien = std::fwrite(d, 1, t, this->out) == t;
                this->enSd += std::chrono::duration<double>(std::chrono::steady_clock::now() - antes).count();
                return bien || this->falla(STATUS_EXTRACT_FAILED);
            }

            bool escribir(const Entrada& e, const std::uint8_t* d, size_t t)
            {
                if (e.metodo == 0) {
                    if (!this->volcar(d, t)) return false;
                    if (this->out && this->toca()) this->guardar(this->pos + t, this->restante - t, true);
                    return true;
                }
                this->z.next_in = const_cast<Bytef*>(d);
                this->z.avail_in = t;
                while (this->z.avail_in > 0) {
                    this->z.next_out = this->salida.data();
                    this->z.avail_out = this->salida.size();
                    // Cuando toca guardar, zlib se detiene al terminar el bloque.
                    const bool guardo = this->out && this->toca();
                    const uInt habia = this->z.avail_in;
                    const int r = inflate(&this->z, guardo ? Z_BLOCK : Z_NO_FLUSH);
                    if (this->z.avail_in < habia) this->ultimoByte = this->z.next_in[-1];
                    if (r != Z_OK && r != Z_STREAM_END && r != Z_BUF_ERROR) return this->falla(STATUS_CORRUPT_ARCHIVE);
                    const size_t hechos = this->salida.size() - this->z.avail_out;
                    if (hechos && !this->volcar(this->salida.data(), hechos)) return false;
                    if (r == Z_STREAM_END) break;
                    if (guardo && (this->z.data_type & 128) && !(this->z.data_type & 64)) {
                        const size_t usados = t - this->z.avail_in;
                        this->guardar(this->pos + usados, this->restante - usados, true);
                        this->ultimoPunto = std::chrono::steady_clock::now();  // aunque no se haya podido
                        continue;
                    }
                    if (r == Z_BUF_ERROR && hechos == 0) break;
                }
                return true;
            }

            bool terminar(const Entrada& e)
            {
                if (this->inflando) {
                    // Lo que quede adentro de zlib.
                    for (;;) {
                        this->z.next_out = this->salida.data();
                        this->z.avail_out = this->salida.size();
                        const int r = inflate(&this->z, Z_FINISH);
                        const size_t hechos = this->salida.size() - this->z.avail_out;
                        if (hechos && !this->volcar(this->salida.data(), hechos)) return false;
                        if (r == Z_STREAM_END || hechos == 0) break;
                    }
                    inflateEnd(&this->z);
                    this->inflando = false;
                }
                bool ok = this->escritos == e.descomprimido && this->crc == e.crc;
                if (this->out && fclose(this->out) != 0) ok = false;
                this->out = nullptr;
                if (!ok) return this->falla(STATUS_CORRUPT_ARCHIVE);
                ++this->k;
                this->enSdAntes += e.descomprimido;
                this->dentroGuardado = false;
                this->estado = Estado::Saltar;
                if (this->toca()) this->guardarInicio();
                return true;
            }
        };

        /* Antes de seguir: que lo que ya se instalo siga ahi. De todo se mira el
           tamano; de lo ultimo que se escribio (lo que puede quedar mal si se
           apago de golpe), tambien el contenido. Deja en `malos` lo que hay que
           bajar de nuevo, o hace retroceder el punto. */
        constexpr std::uint64_t REVISAR = 256ull << 20;

        void revisar(const std::vector<Entrada>& entradas, Punto& p, std::vector<std::string>& malos)
        {
            auto& progreso = ProgressEvent::instance();
            const auto rutaDe = [](const Entrada& e) { return std::string(ROOT_PATH) + e.nombre; };
            p.k = std::min<std::uint64_t>(p.k, entradas.size());
            // Un nombre repetido vale por el ultimo, aunque todavia no haya llegado.
            std::map<std::string, size_t> ultimo;
            for (size_t i = 0; i < entradas.size(); ++i) ultimo[entradas[i].nombre] = i;

            std::uint64_t leer = p.dentro ? p.escritos - std::min(p.antes, p.escritos) : 0, cuenta = 0;
            size_t desde = p.k;
            while (desde > 0 && cuenta < REVISAR) {
                --desde;
                if (entradas[desde].descomprimido > REVISAR) break;  // uno enorme ya terminado: su CRC dio bien al cerrarlo
                cuenta += entradas[desde].descomprimido;
            }
            leer += cuenta;
            std::uint64_t leido = 0;
            const auto avanza = [&](size_t n) {
                leido += n;
                progreso.setStep(std::min<int>(progreso.getMax() - 1, leer ? leido * progreso.getMax() / leer : 0));
                return !progreso.getInterupt();
            };

            std::vector<size_t> mal;
            std::uint64_t pesan = 0;
            for (size_t i = 0; i < p.k && !progreso.getInterupt(); ++i) {
                const Entrada& e = entradas[i];
                if (e.nombre.empty() || e.nombre.back() == '/') continue;
                const auto it = ultimo.find(e.nombre);
                if (it == ultimo.end() || it->second != i) continue;
                std::error_code ec;
                const auto pesa = std::filesystem::file_size(rutaDe(e), ec);
                bool bien = !ec && pesa == e.descomprimido;
                if (bien && i >= desde && e.descomprimido <= REVISAR) {
                    std::uint32_t c = crc32(0L, Z_NULL, 0);
                    bien = crcDe(rutaDe(e), 0, e.descomprimido, c, avanza) && c == e.crc;
                }
                if (!bien) {
                    mal.push_back(i);
                    pesan += e.comprimido;
                }
            }
            if (p.dentro) {
                std::uint32_t c = p.crcAntes;
                std::error_code ec;
                const auto pesa = std::filesystem::file_size(rutaDe(entradas[p.k]), ec);
                if (ec || pesa < p.escritos || p.antes > p.escritos || !crcDe(rutaDe(entradas[p.k]), p.antes, p.escritos, c, avanza) || c != p.crc)
                    p.dentro = 0;  // ese archivo, desde el principio
            }
            if (mal.empty() || progreso.getInterupt()) return;
            /* Pocos: se bajan aparte. Si es casi todo lo que hay desde el primero
               (borraron la carpeta), se sigue de corrido desde ahi. */
            const std::uint64_t tramo = (p.k < entradas.size() ? entradas[p.k].posicion : p.pos) - entradas[mal.front()].posicion;
            if (mal.size() > 64 || pesan * 2 >= tramo) {
                p.k = mal.front();
                p.dentro = 0;
                return;
            }
            for (const size_t i : mal) malos.push_back(entradas[i].nombre);
        }

        // Espera sin dejar de atender a Cancelar.
        bool esperar(int segundos)
        {
            for (int i = 0; i < segundos * 10; ++i) {
                if (ProgressEvent::instance().getInterupt()) return false;
                svcSleepThread(100'000'000ull);
            }
            return true;
        }

    }  // namespace

    Indice leerIndice(const std::string& url)
    {
        Indice idx;
        std::string s;
        std::uint64_t total = 0;
        const auto cortada = [](long c) { return c == 0 || c == 429 || (c >= 500 && c < 600); };
        const long primero = download::rango(url, 0, 0, s, &total);
        if (primero != 206 || total < 22) {
            idx.sinRed = cortada(primero);
            idx.motivo = idx.sinRed ? "sin respuesta" : "el servidor no da trozos";
            return idx;
        }
        idx.total = total;
        const std::uint64_t desdeCola = total > 65536 ? total - 65536 : 0;
        std::string cola;
        if (const long c = download::rango(url, desdeCola, total - 1, cola); c != 206) {
            idx.sinRed = cortada(c);
            idx.motivo = "no se pudo leer el final";
            return idx;
        }
        const size_t fin = cola.rfind(std::string("PK\x05\x06", 4));
        if (fin == std::string::npos || fin + 22 > cola.size()) {
            idx.motivo = "no es un zip";
            return idx;
        }
        std::uint64_t tamIndice = u32(cola, fin + 12), desde = u32(cola, fin + 16);
        if (tamIndice == 0xFFFFFFFF || desde == 0xFFFFFFFF || u16(cola, fin + 10) == 0xFFFF) {
            const size_t z64 = cola.rfind(std::string("PK\x06\x06", 4));
            if (z64 == std::string::npos || z64 + 56 > cola.size()) {
                idx.motivo = "zip64 sin su registro";
                return idx;
            }
            tamIndice = u64(cola, z64 + 40);
            desde = u64(cola, z64 + 48);
        }
        if (tamIndice == 0 || desde + tamIndice > total || tamIndice > (64u << 20)) {
            idx.motivo = "indice raro";
            return idx;
        }
        std::string ind;
        if (const long c = download::rango(url, desde, desde + tamIndice - 1, ind); c != 206 || ind.size() != tamIndice) {
            idx.sinRed = c == 206 || cortada(c);
            idx.motivo = "no se pudo leer el indice";
            return idx;
        }

        std::vector<Entrada> crudas;
        std::vector<std::string> nombres;
        size_t p = 0;
        while (p + 46 <= ind.size() && u32(ind, p) == 0x02014b50) {
            Entrada e;
            const std::uint16_t flags = u16(ind, p + 8);
            e.metodo = u16(ind, p + 10);
            e.crc = u32(ind, p + 16);
            e.comprimido = u32(ind, p + 20);
            e.descomprimido = u32(ind, p + 24);
            const std::uint16_t largo = u16(ind, p + 28), extra = u16(ind, p + 30), comentario = u16(ind, p + 32);
            e.posicion = u32(ind, p + 42);
            if (p + 46 + largo + extra > ind.size()) break;
            e.nombre = ind.substr(p + 46, largo);
            // zip64: los que no entran en 32 bits van en el extra 0x0001, en este orden.
            size_t q = p + 46 + largo;
            const size_t finExtra = q + extra;
            while (q + 4 <= finExtra) {
                const std::uint16_t id = u16(ind, q), tam = u16(ind, q + 2);
                if (id == 1) {
                    size_t r = q + 4;
                    if (e.descomprimido == 0xFFFFFFFF && r + 8 <= q + 4 + tam) { e.descomprimido = u64(ind, r); r += 8; }
                    if (e.comprimido == 0xFFFFFFFF && r + 8 <= q + 4 + tam) { e.comprimido = u64(ind, r); r += 8; }
                    if (e.posicion == 0xFFFFFFFF && r + 8 <= q + 4 + tam) { e.posicion = u64(ind, r); r += 8; }
                }
                q += 4 + tam;
            }
            p += 46 + largo + extra + comentario;
            if (flags & 1) {
                idx.motivo = "zip cifrado";
                return idx;
            }
            if (e.metodo != 0 && e.metodo != 8) {
                idx.motivo = "compresion " + std::to_string(e.metodo);
                return idx;
            }
            // Nada fuera de la SD ni basura de macOS.
            if (e.nombre.rfind("__MACOSX", 0) == 0) continue;
            if (e.nombre.empty() || e.nombre[0] == '/' || e.nombre.find("..") != std::string::npos || e.nombre.find('\\') != std::string::npos) {
                idx.motivo = "ruta rara: " + e.nombre;
                return idx;
            }
            nombres.push_back(e.nombre);
            crudas.push_back(e);
        }
        if (crudas.empty()) {
            idx.motivo = "zip vacio";
            return idx;
        }
        const std::string quitar = envoltorio(nombres);
        bool nroPrincipal = false;
        for (auto& e : crudas) {
            if (!quitar.empty()) e.nombre = e.nombre.substr(quitar.size());
            idx.descomprimido += e.descomprimido;
            const std::string bajo = minusculas(e.nombre);
            if (bajo.rfind("switch/", 0) == 0 && bajo.size() > 4 && bajo.compare(bajo.size() - 4, 4, ".nro") == 0) {
                /* Con varias apps (Black Ops II: t6game, t6mp y t6zm), el acceso
                   directo va a la que se llama como su carpeta; si ninguna, la primera. */
                const size_t barra = bajo.rfind('/');
                const size_t antes = bajo.rfind('/', barra - 1);
                const bool principal = antes != std::string::npos && bajo.substr(antes + 1, barra - antes - 1) == bajo.substr(barra + 1, bajo.size() - barra - 5);
                if (idx.nro.empty() || (principal && !nroPrincipal)) {
                    idx.nro = std::string(ROOT_PATH) + e.nombre;
                    nroPrincipal = principal;
                }
            }
        }
        std::sort(crudas.begin(), crudas.end(), [](const Entrada& a, const Entrada& b) { return a.posicion < b.posicion; });
        for (size_t i = 1; i < crudas.size(); ++i)
            if (crudas[i].posicion == crudas[i - 1].posicion) {
                idx.motivo = "dos archivos en la misma posicion";
                return idx;
            }
        idx.entradas = std::move(crudas);
        idx.apto = true;
        return idx;
    }

    bool leerAvance(const std::string& punto, Avance& out)
    {
        Punto p;
        std::vector<std::uint8_t> ventana;
        if (!leerPunto(punto, p, ventana) || p.total == 0) return false;
        out.bajado = std::min(p.pos, p.total);
        out.total = p.total;
        out.enSd = p.enSd;
        return true;
    }

    void olvidar(const std::string& punto)
    {
        std::remove(punto.c_str());
        std::remove((punto + ".nuevo").c_str());
    }

    long instalar(const std::string& url, const Indice& indice, const std::string& punto)
    {
        auto& progreso = ProgressEvent::instance();
        const std::uint64_t huella = huellaDe(indice.entradas);
        Punto p;
        std::vector<std::uint8_t> ventana;
        std::vector<std::string> malos;
        // Otro zip con la misma direccion (lo subieron de nuevo): desde el principio.
        bool sigue = leerPunto(punto, p, ventana) && p.huella == huella && p.total == indice.total && p.k <= indice.entradas.size() &&
                     !(p.dentro && p.k >= indice.entradas.size());
        if (sigue) {
            actividad::paso(actividad::texto("retomando"));
            revisar(indice.entradas, p, malos);
            if (progreso.getInterupt()) return STATUS_DOWNLOAD_FAILED;
        }
        else
            p = {};

        s64 libre = 0;
        // Un margen de 32 MB: la SD no se llena justo hasta el borde.
        const std::uint64_t hay = sigue ? std::min(p.enSd, indice.descomprimido) : 0;
        if (R_SUCCEEDED(fs::getFreeStorageSD(libre)) && (std::uint64_t)libre < indice.descomprimido - hay + (32ull << 20))
            return STATUS_NO_SPACE;

        Escritor escritor(indice.entradas);
        escritor.guardarEn(punto, huella, indice.total);
        if (sigue && !escritor.retomar(p, ventana)) {
            p.dentro = 0;
            escritor.retomar(p, ventana);
        }
        if (!malos.empty()) {
            const long c = instalarSolo(url, indice, malos);
            if (c != 200) return c;  // el punto sigue ahi
        }

        /* Se baja hasta terminar. Si la red se corta, se vuelve a pedir desde el
           byte que falta: hasta unos tres minutos seguidos sin que llegue nada. */
        constexpr int ESPERAS[] = {1, 2, 4, 8, 15, 30, 30, 30, 30};
        size_t intento = 0, repetido = 0, archivoMalo = SIZE_MAX;
        long final = 0;
        actividad::paso(actividad::texto("descargando", actividad::nombre(url)));
        while (!escritor.completo()) {
            const std::uint64_t desde = escritor.posicion();
            const long codigo = download::enVivoDesde(url, desde, indice.total, [&escritor](const std::uint8_t* d, std::size_t n) { return escritor.recibir(d, n); });
            if (escritor.completo()) break;
            if (progreso.getInterupt()) {
                final = STATUS_DOWNLOAD_FAILED;
                break;
            }
            if (escritor.error() == STATUS_CORRUPT_ARCHIVE) {
                // Un archivo que no da su CRC se repite, solo ese.
                if (archivoMalo != escritor.archivo()) repetido = 0;
                archivoMalo = escritor.archivo();
                escritor.rehacer();
                if (++repetido <= 2) continue;
                final = STATUS_CORRUPT_ARCHIVE;
                break;
            }
            if (escritor.error()) {
                final = escritor.error();
                break;
            }
            const bool pasa = codigo == 0 || codigo == 206 || codigo == 408 || codigo == 429 || (codigo >= 500 && codigo < 600);
            if (!pasa) {
                final = codigo >= 400 ? codigo : STATUS_INCOMPLETE_DOWNLOAD;
                break;
            }
            if (escritor.posicion() - desde > (1u << 20)) intento = 0;
            escritor.guardarAlCortar();
            if (intento >= std::size(ESPERAS)) {
                final = STATUS_DOWNLOAD_FAILED;
                break;
            }
            progreso.setSpeed(0);
            actividad::paso(actividad::texto("reintentando"));
            if (!esperar(ESPERAS[intento++])) {
                final = STATUS_DOWNLOAD_FAILED;
                break;
            }
        }
        if (indice.total >= 8u * 1024u * 1024u)
            if (FILE* f = std::fopen((std::string(CONFIG_PATH) + "velocidad.log").c_str(), "a")) {
                std::fprintf(f, "  de eso, solo escribir en la SD %.1f s\n", escritor.segundosSd());
                std::fclose(f);
            }
        if (escritor.completo()) {
            olvidar(punto);
            progreso.setStep(progreso.getMax());
            return 200;
        }
        escritor.guardarAlCortar();
        return final ? final : STATUS_DOWNLOAD_FAILED;
    }

    long instalarSolo(const std::string& url, const Indice& indice, const std::vector<std::string>& archivos)
    {
        // Primero se busca todo: si falta uno, no se toca nada.
        std::vector<const Entrada*> elegidas;
        std::uint64_t ocupa = 0;
        for (const auto& nombre : archivos) {
            const auto it = std::find_if(indice.entradas.begin(), indice.entradas.end(), [&nombre](const Entrada& e) { return e.nombre == nombre; });
            if (it == indice.entradas.end()) return STATUS_CORRUPT_ARCHIVE;
            elegidas.push_back(&*it);
            ocupa += it->descomprimido;
        }
        s64 libre = 0;
        if (R_SUCCEEDED(fs::getFreeStorageSD(libre)) && (std::uint64_t)libre < ocupa + (32ull << 20))
            return STATUS_NO_SPACE;
        for (const Entrada* e : elegidas) {
            // La cabecera local dice cuanto mide el nombre y el extra antes de los datos.
            std::string cab;
            if (download::rango(url, e->posicion, e->posicion + 29, cab) != 206 || cab.size() != 30 || u32(cab, 0) != 0x04034b50)
                return STATUS_CORRUPT_ARCHIVE;
            const std::uint64_t fin = e->posicion + 30 + u16(cab, 26) + u16(cab, 28) + e->comprimido;
            /* Se escribe aparte y se cambia de nombre al final: si se corta o
               el CRC no da, el archivo de antes sigue entero. */
            std::vector<Entrada> una(1, *e);
            una[0].posicion = 0;
            una[0].nombre = e->nombre + ".oqbnuevo";
            const std::string temporal = std::string(ROOT_PATH) + una[0].nombre, destino = std::string(ROOT_PATH) + e->nombre;
            long codigo = 0, error = 0;
            bool completo = false;
            {
                Escritor escritor(una);
                codigo = download::enVivoRango(url, e->posicion, fin - 1, [&escritor](const std::uint8_t* d, std::size_t n) { return escritor.recibir(d, n); });
                error = escritor.error();
                completo = escritor.completo();
            }
            if (error || codigo != 206 || !completo) {
                std::remove(temporal.c_str());
                if (error) return error;
                return codigo == 0 ? STATUS_DOWNLOAD_FAILED : (codigo >= 400 ? codigo : STATUS_INCOMPLETE_DOWNLOAD);
            }
            std::remove(destino.c_str());
            if (std::rename(temporal.c_str(), destino.c_str()) != 0) return STATUS_EXTRACT_FAILED;
        }
        return 200;
    }

}  // namespace zipvivo
