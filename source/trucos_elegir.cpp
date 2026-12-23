#include "trucos_elegir.hpp"

#include <borealis.hpp>
#include <switch.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <set>
#include <vector>

#include "desliz.hpp"
#include "ventana_aviso.hpp"
#include "download_cheats_page.hpp"
#include "oqb_theme.hpp"
#include "trucos_archivo.hpp"
#include "trucos_page.hpp"
#include "utils.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {
    bool encendidosDeFabrica()
    {
        u8 v = 0;
        u64 tam = 0;
        return R_SUCCEEDED(setsysGetSettingsItemValue("atmosphere", "dmnt_cheats_enabled_by_default", &v, sizeof(v), &tam)) && tam == sizeof(v) && v;
    }

    // "01# 999 Apples" -> "999 Apples": el numero solo ordena el archivo.
    std::string bonito(const std::string& n)
    {
        size_t i = 0;
        while (i < n.size() && std::isdigit(static_cast<unsigned char>(n[i]))) ++i;
        if (!i || i >= n.size() || n[i] != '#') return n;
        const size_t a = n.find_first_not_of(' ', i + 1);
        return a == std::string::npos ? n : n.substr(a);
    }

    std::string cortar(NVGcontext* vg, const std::string& t, float ancho)
    {
        if (nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr) <= ancho) return t;
        std::string s = t;
        while (!s.empty()) {
            while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
            if (!s.empty()) s.pop_back();
            if (nvgTextBounds(vg, 0, 0, (s + "…").c_str(), nullptr, nullptr) <= ancho) return s + "…";
        }
        return "…";
    }

    class Vista : public brls::View
    {
        static constexpr float FILA = 61.0f, TARJETA = 54.0f;
        const u64 tid;
        const std::string bid, carpeta, ruta;
        std::vector<trucosArchivo::Truco> trucos;
        trucosArchivo::Interruptores guardados;  // como estan en el archivo, tambien los de otras versiones
        std::map<std::string, bool> si;
        std::vector<int> secciones[2];  // del juego, graficos
        int seccion = 0, elegido = 0, hint = -1;
        size_t enTotal = 0;
        bool ajustado = false, abiertoAlEntrar = false;
        Desliz desliz;
        trucos::JuegoInstalado juego;
        int icono = -1;

        const std::vector<int>& lista() const { return this->secciones[this->seccion]; }
        int cuantosSi() const
        {
            return std::count_if(this->trucos.begin(), this->trucos.end(), [this](const auto& t) { return this->si.at(t.nombre); });
        }
        std::set<std::string> encendidos() const
        {
            std::set<std::string> out;
            for (const auto& [n, v] : this->si)
                if (v) out.insert(n);
            return out;
        }

        void mover(int d)
        {
            this->desliz.cortar();
            this->elegido = std::clamp(this->elegido + d, 0, std::max(0, (int)this->lista().size() - 1));
        }

        void irA(int s)
        {
            if (this->secciones[s].empty() || s == this->seccion) return;
            this->seccion = s;
            this->elegido = 0;
            this->desliz.arriba();
        }

        bool guardar()
        {
            trucosArchivo::Interruptores v = this->guardados;
            std::set<std::string> estan;
            for (auto& [n, val] : v) {
                estan.insert(n);
                if (const auto it = this->si.find(n); it != this->si.end()) val = it->second;
            }
            for (const auto& t : this->trucos)
                if (!estan.count(t.nombre)) v.emplace_back(t.nombre, this->si[t.nombre]);
            // Primero los trucos: un encendido que no esta en el archivo no haria nada.
            if (!trucosArchivo::ajustar(this->ruta, this->encendidos()) || !trucosArchivo::guardarInterruptores(this->carpeta, v)) return false;
            this->guardados = v;
            return true;
        }

        // Aplica un cambio y lo deshace si no se pudo guardar.
        void cambiar(const std::map<std::string, bool>& nuevo)
        {
            if (trucosElegir::abierto(this->tid)) {
                util::showDialogBoxInfo("menus/trucos/e_abierto"_i18n);
                return;
            }
            const auto antes = this->si;
            this->si = nuevo;
            if (this->encendidos().size() > trucosArchivo::MAXIMO) {
                this->si = antes;
                util::showDialogBoxInfo(fmt::format("menus/trucos/e_tope"_i18n, trucosArchivo::MAXIMO));
                return;
            }
            if (!this->guardar()) {
                this->si = antes;
                util::showDialogBoxInfo("menus/trucos/e_error"_i18n);
            }
        }

        void alternar()
        {
            if (this->elegido >= (int)this->lista().size()) return;
            auto nuevo = this->si;
            bool& v = nuevo[this->trucos[this->lista()[this->elegido]].nombre];
            v = !v;
            this->cambiar(nuevo);
        }

        void borrar()
        {
            VentanaAviso* d = new VentanaAviso("menus/trucos/e_borrar_pregunta"_i18n);
            d->addButton("menus/common/back"_i18n, [d](brls::View*) { d->close(); });
            d->addButton("menus/trucos/e_borrar_si"_i18n, [this, d](brls::View*) {
                cheats_util::DeleteCheats(this->tid, this->bid);
                d->close([] { brls::Application::popView(); });
            });
            d->setCancelable(true);
            d->peligro(1);
            d->open();
        }

    public:
        Vista(u64 tid, const std::string& bid, const std::string& texto) :
            tid(tid), bid(bid), carpeta(util::getContentsPath() + util::formatApplicationId(tid) + "/cheats/"), ruta(carpeta + bid + ".txt")
        {
            this->trucos = trucosArchivo::elegibles(texto);
            this->enTotal = trucosArchivo::cuantos(texto);
            this->guardados = trucosArchivo::interruptores(this->carpeta);
            const bool fabrica = encendidosDeFabrica();
            for (const auto& t : this->trucos) this->si[t.nombre] = fabrica;
            for (const auto& [n, v] : this->guardados)
                if (const auto it = this->si.find(n); it != this->si.end()) it->second = v;
            for (int i = 0; i < (int)this->trucos.size(); ++i) this->secciones[this->trucos[i].grafico].push_back(i);
            if (this->secciones[0].empty()) this->seccion = 1;
            this->ajustado = trucosArchivo::excede(texto);
            this->abiertoAlEntrar = trucosElegir::abierto(tid);
            if (this->ajustado && !this->abiertoAlEntrar) trucosArchivo::ajustar(this->ruta, this->encendidos());
            this->juego = trucos::leerJuego(tid);

            this->registerAction("", brls::Key::DUP, [this] { this->mover(-1); return true; }, true);
            this->registerAction("", brls::Key::DDOWN, [this] { this->mover(1); return true; }, true);
            if (!this->secciones[0].empty() && !this->secciones[1].empty()) {
                this->registerAction("menus/trucos/e_seccion"_i18n, brls::Key::R, [this] { this->irA(1 - this->seccion); return true; });
                this->registerAction("", brls::Key::L, [this] { this->irA(1 - this->seccion); return true; }, true);
            }
            this->registerAction("menus/trucos/e_borrar"_i18n, brls::Key::X, [this] { this->borrar(); return true; });
            this->registerAction("menus/trucos/e_apagar_todos"_i18n, brls::Key::Y, [this] {
                auto nuevo = this->si;
                for (auto& [n, v] : nuevo) v = false;
                if (nuevo != this->si) this->cambiar(nuevo);
                return true;
            });
            this->registerAction("menus/trucos/e_encender"_i18n, brls::Key::A, [this] { this->alternar(); return true; });
        }

        ~Vista() override
        {
            if (this->icono > 0) nvgDeleteImage(brls::Application::getNVGContext(), this->icono);
        }

        brls::View* getDefaultFocus() override { return this; }
        void onFocusGained() override { this->focused = true; }
        void onFocusLost() override { this->focused = false; }
        void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override {}
        bool onTouchDrag(float dx, float dy, bool fin) override
        {
            this->desliz.arrastrar(dy, fin);
            return true;
        }

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            this->touchZones.clear();
            const NVGcolor tinta = this->a(ctx->theme->textColor), gris = this->a(oqb::grisTexto()), acento = this->a(oqb::acentoFuerte());
            const int normal = ctx->fontStash->regular;
            const auto caja = [&](float cx, float cy, float w, float h, float r, NVGcolor c) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, cx, cy, w, h, r);
                nvgFillColor(vg, c);
                nvgFill(vg);
            };
            const auto linea = [&](float tx, float ty, const std::string& t, float tam, NVGcolor c, float ancho, int alin = NVG_ALIGN_LEFT) {
                nvgFontFaceId(vg, normal);
                nvgFontSize(vg, tam);
                nvgTextAlign(vg, alin | NVG_ALIGN_MIDDLE);
                nvgFillColor(vg, c);
                nvgBeginPath(vg);
                nvgText(vg, tx, ty, cortar(vg, t, ancho).c_str(), nullptr);
            };
            const auto con = [this](NVGcolor c, float alfa) {
                c.a = alfa;
                return this->a(c);
            };
            const float izq = x + 30.0f, anchoIzq = 700.0f, der = izq + 748.0f, anchoDer = x + width - 30.0f - der;

            // Las dos secciones.
            float px = izq;
            for (int s = 0; s < 2; ++s) {
                if (this->secciones[s].empty()) continue;
                const std::string t = fmt::format("{} · {}", s ? "menus/trucos/e_graficos"_i18n : "menus/trucos/e_del_juego"_i18n, this->secciones[s].size());
                nvgFontFaceId(vg, normal);
                nvgFontSize(vg, 17.0f);
                const float w = nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr) + 26.0f;
                const bool esta = s == this->seccion;
                caja(px, y + 17.0f, w, 30.0f, 15.0f, esta ? tinta : this->a(oqb::velo(18)));
                linea(px + w / 2, y + 33.0f, t, 17.0f, esta ? this->a(ctx->theme->backgroundColorRGB) : gris, w, NVG_ALIGN_CENTER);
                this->touchZone(px, y + 10.0f, w, 44.0f, [this, s] { this->irA(s); });
                px += w + 10.0f;
            }

            // La lista, con un interruptor por truco.
            const auto& l = this->lista();
            const float listaY = y + 62.0f, fondo = y + height, alto = height - 66.0f;
            this->desliz.paso(l.size() * FILA - alto, this->elegido * FILA, (this->elegido + 1) * FILA, alto);
            if (!this->desliz.libre() && !l.empty()) {
                const int pri = std::max(0, (int)std::ceil(this->desliz.limitada() / FILA - 0.01f));
                const int ult = std::min((int)l.size() - 1, (int)std::floor((this->desliz.limitada() + alto) / FILA + 0.01f) - 1);
                this->elegido = std::clamp(this->elegido, pri, std::max(pri, ult));
            }
            nvgSave(vg);
            nvgIntersectScissor(vg, izq - 4.0f, listaY, anchoIzq + 8.0f, fondo - listaY);
            for (int i = std::max(0, (int)std::floor(this->desliz.pos / FILA)); i < (int)l.size(); ++i) {
                const float fy = listaY + i * FILA - this->desliz.pos;
                if (fy >= fondo) break;
                const auto& t = this->trucos[l[i]];
                const bool sel = i == this->elegido, on = this->si.at(t.nombre);
                Desliz::zona(this, izq, fy, anchoIzq, FILA, listaY, fondo, [this, i] {
                    this->elegido = i;
                    this->alternar();
                });
                caja(izq, fy, anchoIzq, TARJETA, 13.0f, this->a(sel ? oqb::tarjetaElegida() : oqb::tarjeta()));
                if (sel) {
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg, izq + 1.5f, fy + 1.5f, anchoIzq - 3.0f, TARJETA - 3.0f, 12.0f);
                    nvgStrokeColor(vg, acento);
                    nvgStrokeWidth(vg, 3.0f);
                    nvgStroke(vg);
                }
                linea(izq + 22.0f, fy + 28.0f, bonito(t.nombre), 20.0f, tinta, anchoIzq - 122.0f);
                const float ix = izq + anchoIzq - 74.0f, iy = fy + 14.0f;
                caja(ix, iy, 52.0f, 26.0f, 13.0f, on ? acento : this->a(oqb::velo(50)));
                nvgBeginPath(vg);
                nvgCircle(vg, on ? ix + 39.0f : ix + 13.0f, iy + 13.0f, 10.0f);
                nvgFillColor(vg, this->a(on ? (oqb::oscuro() ? oqb::sobreAcento() : nvgRGB(255, 255, 255)) : oqb::grisTexto()));
                nvgFill(vg);
            }
            nvgRestore(vg);

            caja(der - 24.0f, y + 18.0f, 1.0f, height - 36.0f, 0.0f, this->a(ctx->theme->sidebarSeparatorColor));

            // El juego y su version.
            float dy = y + 20.0f;
            if (this->icono == -1) {
                this->icono = this->juego.icono.empty() ? 0 : nvgCreateImageMem(vg, 0, this->juego.icono.data(), this->juego.icono.size());
                if (this->icono < 0) this->icono = 0;
            }
            nvgBeginPath(vg);
            nvgRoundedRect(vg, der, dy, 80.0f, 80.0f, 15.0f);
            if (this->icono > 0) nvgFillPaint(vg, nvgImagePattern(vg, der, dy, 80.0f, 80.0f, 0, this->icono, this->getAlpha()));
            else nvgFillColor(vg, this->a(oqb::velo(25)));
            nvgFill(vg);
            linea(der + 98.0f, dy + 27.0f, fmt::format("menus/trucos/tienes"_i18n, trucos::nombreVersion(this->juego.visible, this->juego.version)), 18.0f, tinta, anchoDer - 98.0f);
            linea(der + 98.0f, dy + 55.0f, fmt::format("menus/trucos/build_id"_i18n, this->bid), 15.0f, gris, anchoDer - 98.0f);
            dy += 96.0f;

            // Cuantos hay encendidos.
            const int n = this->cuantosSi();
            const NVGcolor verde = n ? oqb::verdeTexto() : oqb::grisTexto();
            caja(der, dy, anchoDer, 104.0f, 18.0f, n ? con(oqb::verdeTexto(), 0.13f) : this->a(oqb::velo(20)));
            int fuerte = nvgFindFont(vg, "bebas");
            if (fuerte < 0) fuerte = nvgCreateFont(vg, "bebas", "romfs:/fonts/BebasNeue-Regular.ttf");
            const std::string cifra = std::to_string(n);
            nvgFontFaceId(vg, fuerte >= 0 ? fuerte : normal);
            nvgFontSize(vg, 66.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, this->a(verde));
            nvgBeginPath(vg);
            nvgText(vg, der + 22.0f, dy + 42.0f, cifra.c_str(), nullptr);
            const float cx = der + 38.0f + nvgTextBounds(vg, 0, 0, cifra.c_str(), nullptr, nullptr);
            linea(cx, dy + 28.0f, n == 1 ? "menus/trucos/e_encendido"_i18n : "menus/trucos/e_encendidos"_i18n, 20.0f, tinta, der + anchoDer - cx - 12.0f);
            linea(cx, dy + 54.0f, fmt::format("menus/trucos/e_de"_i18n, this->trucos.size()), 16.0f, gris, der + anchoDer - cx - 12.0f);
            linea(der + 22.0f, dy + 85.0f, "menus/trucos/e_cuando"_i18n, 15.0f, gris, anchoDer - 40.0f);
            dy += 116.0f;

            const auto nota = [&](const std::string& titulo, const std::string& cuerpo, NVGcolor color, NVGcolor fondoNota) {
                nvgFontFaceId(vg, normal);
                nvgFontSize(vg, 15.0f);
                nvgTextLineHeight(vg, 1.3f);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                float b[4];
                nvgTextBoxBounds(vg, 0, 0, anchoDer - 44.0f, cuerpo.c_str(), nullptr, b);
                const float h = 52.0f + b[3] - b[1];
                caja(der, dy, anchoDer, h, 18.0f, fondoNota);
                linea(der + 22.0f, dy + 24.0f, titulo, 18.0f, color, anchoDer - 40.0f);
                nvgFontSize(vg, 15.0f);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                nvgFillColor(vg, tinta);
                nvgBeginPath(vg);
                nvgTextBox(vg, der + 22.0f, dy + 41.0f, anchoDer - 44.0f, cuerpo.c_str(), nullptr);
                nvgTextLineHeight(vg, 1.0f);
                dy += h + 12.0f;
            };
            if (this->abiertoAlEntrar)
                nota("menus/trucos/e_n_abierto"_i18n, "menus/trucos/e_abierto"_i18n, this->a(oqb::doradoTexto()), con(oqb::doradoTexto(), 0.13f));
            else
                nota("menus/trucos/e_n_par"_i18n, "menus/trucos/e_n_par_sub"_i18n, acento, this->a(oqb::tarjeta()));
            if (this->ajustado) {
                const bool muchos = this->enTotal > trucosArchivo::MAXIMO;
                nota(muchos ? "menus/trucos/e_n_muchos"_i18n : "menus/trucos/e_n_roto"_i18n,
                     muchos ? fmt::format("menus/trucos/e_n_muchos_sub"_i18n, trucosArchivo::MAXIMO, this->enTotal) : "menus/trucos/e_n_roto_sub"_i18n,
                     this->a(oqb::doradoTexto()), con(oqb::doradoTexto(), 0.13f));
            }

            // Lo que hace A con el elegido.
            const int h = this->elegido < (int)l.size() && this->si.at(this->trucos[l[this->elegido]].nombre);
            if (h != this->hint) {
                this->hint = h;
                this->updateActionHint(brls::Key::A, h ? "menus/trucos/e_apagar"_i18n : "menus/trucos/e_encender"_i18n);
                brls::Application::getGlobalHintsUpdateEvent()->fire();
            }
        }
    };
}  // namespace

bool trucosElegir::abierto(uint64_t tid)
{
    u64 pid = 0, actual = 0;
    return R_SUCCEEDED(pmdmntGetApplicationProcessId(&pid)) && R_SUCCEEDED(pminfoGetProgramId(&actual, pid)) && actual == tid;
}

bool trucosElegir::abrir(uint64_t tid, const std::string& bid, const std::string& nombre)
{
    const std::string texto = trucosArchivo::completo(util::getContentsPath() + util::formatApplicationId(tid) + "/cheats/" + bid + ".txt");
    if (trucosArchivo::elegibles(texto).empty()) return false;
    brls::AppletFrame* marco = new brls::AppletFrame(true, true);
    marco->setTitle(nombre);
    marco->setContentView(new Vista(tid, bid, texto));
    brls::Application::pushView(marco);
    return true;
}
