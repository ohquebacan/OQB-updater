#include "download.hpp"
#include "soporte.hpp"

#include "textos.hpp"
#include "vista_oqb.hpp"

#include <curl/curl.h>
#include <switch.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <ctime>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>

#include <borealis.hpp>
#include <json.hpp>

#include "constants.hpp"
#include "fs.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace soporte {

    namespace {

        const std::string DISPOSITIVO = std::string(CONFIG_PATH) + "reporte-id";
        const std::string ULTIMO = std::string(CONFIG_PATH) + "reporte-ultimo";
        const std::string CONTACTO = std::string(CONFIG_PATH) + "reporte-contacto";

        std::string leer(const std::string& ruta)
        {
            std::ifstream f(ruta);
            std::string s;
            std::getline(f, s);
            return s;
        }

        void escribir(const std::string& ruta, const std::string& valor)
        {
            fs::createTree(CONFIG_PATH);
            std::ofstream f(ruta, std::ios::trunc);
            f << valor << "\n";
        }

        /* Un numero al azar guardado en la SD: agrupa los reportes de la misma
           consola y es lo que bloquea el boton «Bloquear». No sale de nada de
           la consola (ni serie ni cuenta). */
        std::string dispositivo()
        {
            std::string id = leer(DISPOSITIVO);
            const bool valido = id.size() == 16 && std::all_of(id.begin(), id.end(), [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            });
            if (valido) return id;
            u8 bytes[8] = {};
            csrngGetRandomBytes(bytes, sizeof(bytes));
            id.clear();
            for (u8 b : bytes) id += fmt::format("{:02x}", b);
            escribir(DISPOSITIVO, id);
            return id;
        }

        std::string porcentaje(const std::string& s)
        {
            std::string out;
            for (unsigned char c : s) {
                if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += static_cast<char>(c);
                else out += fmt::format("%{:02X}", c);
            }
            return out;
        }

        std::string firmware()
        {
            SetSysFirmwareVersion ver;
            return R_SUCCEEDED(setsysGetFirmwareVersion(&ver)) ? std::string(ver.display_version) : "";
        }

        size_t juntar(void* datos, size_t tam, size_t n, void* destino)
        {
            auto* s = static_cast<std::string*>(destino);
            const size_t total = tam * n;
            if (s->size() < 16 * 1024) s->append(static_cast<char*>(datos), total);
            return total;
        }

        int avance(void* p, curl_off_t, curl_off_t, curl_off_t subirTotal, curl_off_t subido)
        {
            auto* f = static_cast<std::function<void(float)>*>(p);
            if (*f && subirTotal > 0) (*f)(static_cast<float>(subido) / static_cast<float>(subirTotal));
            return 0;
        }

    }  // namespace

    Resultado enviar(const std::string& ruta, const std::string& app, const std::string& mensaje,
                     const std::string& contacto, std::function<void(float)> progreso)
    {
        Resultado r;
        std::ifstream f(ruta, std::ios::binary);
        const std::string cuerpo((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (cuerpo.empty()) {
            r.error = "no_file";
            return r;
        }

        std::vector<std::string> cabeceras = {
            "Content-Type: text/plain; charset=utf-8",
            "X-OQB-App: " + porcentaje(app),
            std::string("X-TSNX-Version: ") + APP_VERSION,
            "X-OQB-Device: " + dispositivo(),
            "X-TSNX-Firmware: " + firmware(),
            "X-TSNX-Lang: " + textos::idioma(),
            "X-TSNX-Contact: " + porcentaje(contacto),
            "X-TSNX-Message: " + porcentaje(mensaje.substr(0, 1200)),
            "Expect:",
        };
        curl_slist* lista = nullptr;
        for (const auto& c : cabeceras) lista = curl_slist_append(lista, c.c_str());

        std::string respuesta;
        CURL* curl = curl_easy_init();
        download::protegerSockets(curl);
        curl_easy_setopt(curl, CURLOPT_URL, URL);
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, cuerpo.data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(cuerpo.size()));
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, lista);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "OQB-Updater");
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, juntar);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &respuesta);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, avance);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &progreso);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 90L);
        const CURLcode rc = curl_easy_perform(curl);
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &r.http);
        curl_easy_cleanup(curl);
        curl_slist_free_all(lista);

        if (rc != CURLE_OK) {
            r.http = 0;
            return r;
        }
        const auto j = nlohmann::json::parse(respuesta, nullptr, false);
        if (j.is_object()) {
            r.ok = r.http == 200 && j.value("ok", false);
            r.id = j.value("id", std::string());
            r.error = j.value("error", std::string());
        }
        if (r.ok && r.id.empty()) r.ok = false;
        if (r.ok) escribir(ULTIMO, std::to_string(std::time(nullptr)));
        return r;
    }

    long faltaParaEnviar()
    {
        const std::string s = leer(ULTIMO);
        if (s.empty()) return 0;
        long ultimo = 0;
        try {
            ultimo = std::stol(s);
        }
        catch (...) {
            return 0;
        }
        const long pasaron = static_cast<long>(std::time(nullptr)) - ultimo;
        if (pasaron < 0 || pasaron >= ESPERA_SEGUNDOS) return 0;
        return ESPERA_SEGUNDOS - pasaron;
    }

    std::string contactoGuardado() { return leer(CONTACTO); }

    void guardarContacto(const std::string& contacto) { escribir(CONTACTO, contacto); }

    std::string textoError(const Resultado& r)
    {
        if (r.http == 0 && r.error.empty()) return "menus/soporte/err_red"_i18n;
        if (r.error == "rate_limited") return "menus/soporte/err_minuto"_i18n;
        if (r.error == "daily_limit") return "menus/soporte/err_dia"_i18n;
        if (r.error == "blocked") return "menus/soporte/err_bloqueado"_i18n;
        if (r.error == "delivery_failed" || r.http >= 500) return "menus/soporte/err_servicio"_i18n;
        if (r.error == "too_large") return "menus/soporte/err_grande"_i18n;
        if (r.error == "no_file") return "menus/soporte/err_archivo"_i18n;
        return fmt::format("menus/soporte/err_otro"_i18n, r.http);
    }

}  // namespace soporte

namespace {

    using soporte::Resultado;

    // Lo que hace el hilo del envio; la vista lo lee en cada cuadro.
    struct Envio {
        std::atomic<bool> listo{false};
        std::atomic<float> avance{0.0f};
        Resultado resultado;
    };

    std::string recortar(std::string s)
    {
        const auto no = [](unsigned char c) { return !std::isspace(c); };
        s.erase(s.begin(), std::find_if(s.begin(), s.end(), no));
        s.erase(std::find_if(s.rbegin(), s.rend(), no).base(), s.end());
        return s;
    }

    size_t letras(const std::string& s)
    {
        size_t n = 0;
        for (unsigned char c : s)
            if ((c & 0xC0) != 0x80) ++n;
        return n;
    }

    class SoporteView : public vista::Vista
    {
    public:
        ~SoporteView() override
        {
            if (this->hilo.joinable()) this->hilo.join();
        }

        SoporteView(std::string app, std::function<std::string()> generar, std::vector<std::string> incluye)
            : app(std::move(app)), generar(std::move(generar)), incluye(std::move(incluye))
        {
            this->contacto = soporte::contactoGuardado();
            this->accion("menus/soporte/escribir"_i18n, brls::Key::A, [this] { this->pulsarA(); });
            this->accion("menus/soporte/enviar"_i18n, brls::Key::X, [this] { this->enviar(); });
            this->accion("menus/soporte/solo_guardar"_i18n, brls::Key::Y, [this] { this->soloGuardar(); });
            this->accion("menus/soporte/cancelar"_i18n, brls::Key::B, [this] { this->pulsarB(); });
            this->tecla(brls::Key::DUP, [this] { this->mover(-1); });
            this->tecla(brls::Key::DDOWN, [this] { this->mover(1); });
        }

    protected:
        void pintar(const vista::Pincel& p) override;

    private:
        enum class Paso { Formulario, Enviando, Enviado, Error, Guardado };
        enum Foco { Mensaje, Contacto, BotonEnviar };

        std::string app;
        std::function<std::string()> generar;
        std::vector<std::string> incluye;
        std::string mensaje, contacto, ruta, error;
        Paso paso = Paso::Formulario;
        int foco = Mensaje;
        std::shared_ptr<Envio> envio;
        // Sin detach(): en la consola no esta soportado y cerraba la app. Se espera al salir.
        std::thread hilo;
        Resultado resultado;

        bool puedeEnviar() const { return letras(recortar(this->mensaje)) >= soporte::MINIMO_MENSAJE && soporte::faltaParaEnviar() == 0; }

        void mover(int d)
        {
            if (this->paso == Paso::Formulario) this->foco = std::clamp(this->foco + d, (int)Mensaje, (int)BotonEnviar);
        }

        bool pulsarA()
        {
            switch (this->paso) {
                case Paso::Formulario:
                    if (this->foco == Mensaje) {
                        brls::Swkbd::openForText([this](std::string t) { this->mensaje = recortar(t); },
                                                 "menus/soporte/campo_mensaje"_i18n, "menus/soporte/ejemplo"_i18n, 500, this->mensaje, 0, "",
                                                 "menus/soporte/campo_mensaje"_i18n);
                        if (letras(recortar(this->mensaje)) >= soporte::MINIMO_MENSAJE) this->foco = Contacto;
                    }
                    else if (this->foco == Contacto) {
                        brls::Swkbd::openForText([this](std::string t) {
                            t = recortar(t);
                            if (!t.empty() && t[0] == '@') t.erase(0, 1);
                            this->contacto = t;
                            soporte::guardarContacto(t);
                        },
                                                 "menus/soporte/campo_contacto"_i18n, "", 32, this->contacto, 0, "", "usuario");
                        this->foco = BotonEnviar;
                    }
                    else this->enviar();
                    return true;
                case Paso::Error: this->enviarAhora(); return true;
                case Paso::Enviando: return true;
                default: brls::Application::popView(); return true;
            }
        }

        bool pulsarB()
        {
            if (this->paso != Paso::Enviando) brls::Application::popView();
            return true;
        }

        bool asegurarArchivo()
        {
            if (this->ruta.empty()) this->ruta = this->generar();
            if (this->ruta.empty()) {
                this->resultado = Resultado{};
                this->resultado.error = "no_file";
                this->error = soporte::textoError(this->resultado);
                this->paso = Paso::Error;
                return false;
            }
            return true;
        }

        bool soloGuardar()
        {
            if (this->paso != Paso::Formulario) return true;
            if (this->asegurarArchivo()) this->paso = Paso::Guardado;
            return true;
        }

        bool enviar()
        {
            if (this->paso != Paso::Formulario || !this->puedeEnviar()) return true;
            this->enviarAhora();
            return true;
        }

        void enviarAhora()
        {
            // El archivo se arma justo antes de enviar: asi lleva lo ultimo que paso.
            if (!this->asegurarArchivo()) return;
            this->paso = Paso::Enviando;
            this->envio = std::make_shared<Envio>();
            auto e = this->envio;
            const std::string ruta = this->ruta, app = this->app, mensaje = this->mensaje, contacto = this->contacto;
            if (this->hilo.joinable()) this->hilo.join();
            this->hilo = std::thread([e, ruta, app, mensaje, contacto] {
                e->resultado = soporte::enviar(ruta, app, mensaje, contacto, [e](float f) { e->avance = f; });
                e->listo = true;
            });
        }
    };

    void SoporteView::pintar(const vista::Pincel& p)
    {
        if (this->paso == Paso::Enviando && this->envio && this->envio->listo) {
            this->resultado = this->envio->resultado;
            this->envio.reset();
            if (this->resultado.ok) this->paso = Paso::Enviado;
            else {
                this->error = soporte::textoError(this->resultado);
                this->paso = Paso::Error;
            }
        }
        const std::string copia = this->ruta.empty() ? "" : fmt::format("menus/soporte/copia"_i18n, this->ruta);
        const std::string nada = "\u00A0";  // una tecla que en este paso no hace nada
        const bool formulario = this->paso == Paso::Formulario, enviando = this->paso == Paso::Enviando;
        this->ayuda(brls::Key::A, formulario ? (this->foco == BotonEnviar ? "menus/soporte/enviar"_i18n : "menus/soporte/escribir"_i18n)
                                  : enviando ? nada
                                  : this->paso == Paso::Error ? "menus/soporte/reintentar"_i18n
                                                              : "menus/soporte/listo"_i18n);
        this->ayuda(brls::Key::B, formulario ? "menus/soporte/cancelar"_i18n : enviando ? nada : "menus/soporte/cerrar"_i18n);

        switch (this->paso) {
            case Paso::Formulario: {
                p.izq(130.0f, 134.0f, "menus/soporte/cuenta"_i18n, 30.0f, p.texto);
                p.izq(130.0f, 172.0f, "menus/soporte/privado"_i18n, 19.0f, p.tenue);
                const auto campo = [&](int f, float y, float h, const std::string& etiqueta, const std::string& valor, const std::string& vacio) {
                    p.caja(130.0f, y, 610.0f, h, this->foco == f);
                    p.izq(152.0f, y + 28.0f, etiqueta, 18.0f, p.texto, 566.0f);
                    const std::string& t = valor.empty() ? vacio : valor;
                    // Si lo escrito no entra, se achica.
                    float tam = 18.0f;
                    while (tam > 13.0f && p.parrafo(152.0f, y + 48.0f, t, tam, p.texto, 566.0f, tam * 1.5f, false) > y + h - 8.0f) tam -= 1.0f;
                    nvgSave(p.vg);
                    nvgIntersectScissor(p.vg, 130.0f, y, 610.0f, h - 4.0f);
                    p.parrafo(152.0f, y + 48.0f, t, tam, valor.empty() ? vista::Pincel::suave(p.tenue, 0.75f) : p.claro, 566.0f, tam * 1.5f);
                    nvgRestore(p.vg);
                    this->toque(130.0f, y, 610.0f, h, [this, f] {
                        this->foco = f;
                        this->pulsarA();
                    });
                };
                campo(Mensaje, 206.0f, 170.0f, "menus/soporte/campo_mensaje"_i18n, this->mensaje, "menus/soporte/ejemplo"_i18n);
                campo(Contacto, 394.0f, 90.0f, "menus/soporte/campo_contacto"_i18n, this->contacto.empty() ? "" : "@" + this->contacto, "@usuario");

                const long falta = soporte::faltaParaEnviar();
                if (falta > 0) p.izq(130.0f, 515.0f, fmt::format("menus/soporte/espera"_i18n, (falta + 59) / 60), 17.0f, p.dorado, 610.0f);
                else if (letras(recortar(this->mensaje)) < soporte::MINIMO_MENSAJE) p.izq(130.0f, 515.0f, "menus/soporte/falta_mensaje"_i18n, 17.0f, p.dorado, 610.0f);

                p.izq(790.0f, 222.0f, "menus/soporte/lo_enviado"_i18n, 18.0f, p.acento, 360.0f);
                float y = 271.0f;
                for (const auto& t : this->incluye) {
                    p.punto(799.0f, y, 5.0f, p.acento);
                    p.izq(820.0f, y, t, 18.0f, p.claro, 330.0f);
                    y += 52.0f;
                }
                p.parrafo(790.0f, y, "menus/soporte/al_final"_i18n, 17.0f, p.tenue, 360.0f, 26.0f);
                p.boton(640.0f, 597.0f, "menus/soporte/enviar"_i18n, this->foco == BotonEnviar);
                this->toque(462.0f, 569.0f, 356.0f, 56.0f, [this] {
                    this->foco = BotonEnviar;
                    this->enviar();
                });
                break;
            }
            case Paso::Enviando: {
                p.izq(130.0f, 134.0f, "menus/soporte/t_enviando"_i18n, 30.0f, p.texto);
                p.izq(130.0f, 172.0f, "menus/soporte/no_apagues"_i18n, 19.0f, p.tenue);
                const float f = std::clamp(this->envio ? this->envio->avance.load() : 0.0f, 0.0f, 1.0f);
                p.rect(130.0f, 220.0f, 1020.0f, 16.0f, 8.0f, vista::Pincel::suave(p.tenue, 0.25f));
                p.rect(130.0f, 220.0f, std::max(16.0f, 1020.0f * (0.08f + 0.92f * f)), 16.0f, 8.0f, p.fuerte);
                p.izq(130.0f, 268.0f, copia, 16.0f, p.tenue);
                break;
            }
            case Paso::Enviado: {
                p.visto(154.0f, 142.0f, 24.0f);
                p.izq(200.0f, 128.0f, "menus/soporte/t_enviado"_i18n, 30.0f, p.texto);
                p.izq(200.0f, 164.0f, "menus/soporte/dale_codigo"_i18n, 19.0f, p.claro, 950.0f);
                p.caja(130.0f, 220.0f, 1020.0f, 220.0f, true);
                nvgSave(p.vg);
                const int letra = vista::letraTitulos(p.vg);
                if (letra >= 0) nvgFontFaceId(p.vg, letra);
                nvgFontSize(p.vg, 110.0f);
                nvgTextLetterSpacing(p.vg, 6.0f);
                nvgTextAlign(p.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                nvgFillColor(p.vg, p.acento);
                nvgBeginPath(p.vg);
                nvgText(p.vg, 640.0f, 330.0f, this->resultado.id.c_str(), nullptr);
                nvgRestore(p.vg);
                p.izq(130.0f, 476.0f, copia, 16.0f, p.tenue);
                p.boton(640.0f, 597.0f, "menus/soporte/listo"_i18n, true);
                this->toque(462.0f, 569.0f, 356.0f, 56.0f, [this] { this->pulsarA(); });
                break;
            }
            case Paso::Error: {
                p.aviso(154.0f, 142.0f, 24.0f, p.dorado);
                p.izq(200.0f, 142.0f, "menus/soporte/t_no"_i18n, 30.0f, p.dorado);
                float y = p.parrafo(130.0f, 196.0f, this->error, 20.0f, p.texto, 1020.0f, 31.0f);
                if (!copia.empty()) p.parrafo(130.0f, y + 16.0f, "menus/soporte/no_se_perdio"_i18n + " " + copia, 17.0f, p.tenue, 1020.0f, 26.0f);
                p.boton(640.0f, 597.0f, "menus/soporte/reintentar"_i18n, true);
                this->toque(462.0f, 569.0f, 356.0f, 56.0f, [this] { this->pulsarA(); });
                break;
            }
            case Paso::Guardado: {
                p.visto(154.0f, 142.0f, 24.0f);
                p.izq(200.0f, 128.0f, "menus/soporte/t_guardado"_i18n, 30.0f, p.texto);
                p.izq(200.0f, 164.0f, copia, 18.0f, p.claro, 950.0f);
                p.parrafo(130.0f, 210.0f, "menus/soporte/guardado_texto"_i18n, 19.0f, p.tenue, 1020.0f, 30.0f);
                p.boton(640.0f, 597.0f, "menus/soporte/listo"_i18n, true);
                this->toque(462.0f, 569.0f, 356.0f, 56.0f, [this] { this->pulsarA(); });
                break;
            }
        }
    }

}  // namespace

void abrirEnviarSoporte(const std::string& app, std::function<std::string()> generar, std::vector<std::string> incluye)
{
    vista::abrir("menus/soporte/ventana"_i18n, new SoporteView(app, std::move(generar), std::move(incluye)));
}
