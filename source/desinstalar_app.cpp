#include "desinstalar_app.hpp"

#include <algorithm>
#include <borealis.hpp>
#include <cctype>
#include <filesystem>
#include <memory>
#include <set>

#include "actividad.hpp"
#include "app_updates.hpp"
#include "apps_pack.hpp"
#include "confirm_page.hpp"
#include "constants.hpp"
#include "ventana_aviso.hpp"
#include "forwarder.hpp"
#include "nsp_installer.hpp"
#include "ports_page.hpp"
#include "progress_event.hpp"
#include "utils.hpp"
#include "worker_page.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace desinstalar {
    namespace {
        nlohmann::ordered_json manifiestoPack;

        std::string minusculas(std::string t)
        {
            std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return std::tolower(c); });
            return t;
        }

        bool esNro(const std::string& url) { return url.size() > 4 && minusculas(url.substr(url.size() - 4)) == ".nro"; }

        /* Ademas de lo que Ports nunca borra: ajustes de todas las apps, el
           cargador de overlays y su menu (los usan todas), los parches y esta app. */
        bool intocable(const std::string& rel)
        {
            if (ports::rutaIntocable(rel)) return true;
            const std::string r = minusculas(rel);
            for (const char* p : {"config/", "switch/.overlays/ovlmenu.ovl", "atmosphere/contents/420000000007e51a/", "atmosphere/exefs_patches/",
                                  "atmosphere/kip_patches/", "switch/oqb-updater", "switch/aio-switch-updater"})
                if (r.rfind(p, 0) == 0) return true;
            return false;
        }

        // Todas las apps del catalogo (nombre, url), sin repetir.
        std::vector<std::pair<std::string, std::string>> todas(const nlohmann::ordered_json& nxlinks)
        {
            std::vector<std::pair<std::string, std::string>> out;
            std::set<std::string> vistas;
            for (const char* clave : {"apps", "apps_ports"}) {
                const auto sec = nxlinks.find(clave);
                if (sec == nxlinks.end() || !sec->is_object()) continue;
                for (const auto& [nombre, url] : sec->items())
                    if (url.is_string() && vistas.insert(url.get<std::string>()).second) out.emplace_back(nombre, url.get<std::string>());
            }
            return out;
        }

        // Lo que la app dejo en la SD, relativo a la raiz. ok=false si no se pudo saber.
        std::vector<std::string> archivosDe(const nlohmann::ordered_json& nxlinks, const std::string& url, bool& ok)
        {
            if (esNro(url)) {
                std::string ruta = appUpdates::rutaParaAbrir(nxlinks, url);
                if (ruta.empty()) ruta = util::resolveNroDestination(url.substr(url.rfind('/') + 1));
                if (ruta.rfind(ROOT_PATH, 0) == 0) ruta = ruta.substr(std::string(ROOT_PATH).size());
                while (!ruta.empty() && ruta[0] == '/') ruta.erase(0, 1);
                return ruta.empty() ? std::vector<std::string>{} : std::vector<std::string>{ruta};
            }
            return ports::archivosDeZip(nxlinks, url, ok);
        }
    }  // namespace

    void ponerManifiesto(const nlohmann::ordered_json& manifiesto) { manifiestoPack = manifiesto; }

    bool sePuede(const nlohmann::ordered_json& nxlinks, const std::string& url)
    {
        if (url.empty() || nspInstaller::isNspUrl(url)) return false;
        if (minusculas(url).find("oqb-updater") != std::string::npos) return false;
        return appUpdates::isInstalled(nxlinks, url);
    }

    std::string borrar(const nlohmann::ordered_json& nxlinks, const std::string& nombre, const std::string& url)
    {
        auto& progress = ProgressEvent::instance();
        actividad::paso(fmt::format("menus/ports/eliminando_de"_i18n, nombre));
        const auto lista = todas(nxlinks);
        std::vector<std::pair<std::string, std::string>> otras;
        for (const auto& [n, u] : lista)
            if (u != url && !nspInstaller::isNspUrl(u) && appUpdates::isInstalled(nxlinks, u)) otras.emplace_back(n, u);
        progress.setTotalSteps(otras.size() + 2);
        progress.setStep(0);

        // Lo que traen las otras apps instaladas y el pack se queda.
        std::set<std::string> deOtras;
        for (const auto& [n, u] : otras) {
            actividad::paso(fmt::format("menus/ports/revisando_comparte"_i18n, n));
            bool ok = true;
            for (const auto& f : archivosDe(nxlinks, u, ok)) deOtras.insert(minusculas(f));
            progress.incrementStep(1);
        }
        for (const auto& p : appsPack::delPackActual(manifiestoPack)) {
            if (p.catalogo == url || p.nombre == nombre) continue;
            for (const auto& a : p.archivos) {
                std::string r = a.ruta;
                while (!r.empty() && r[0] == '/') r.erase(0, 1);
                deOtras.insert(minusculas(r));
            }
        }

        actividad::paso(fmt::format("menus/ports/leyendo_lista"_i18n, nombre));
        bool ok = true;
        const std::vector<std::string> archivos = archivosDe(nxlinks, url, ok);
        progress.incrementStep(1);
        if (!ok || archivos.empty()) {
            progress.setStep(progress.getMax());
            return "menus/apps/eliminar_sin_red"_i18n;
        }

        progress.setTotalSteps(archivos.size() + 1);
        progress.setStep(0);
        std::set<std::string> carpetas;
        std::vector<std::string> nros;
        for (const auto& rel : archivos) {
            progress.incrementStep(1);
            if (intocable(rel) || deOtras.count(minusculas(rel))) continue;
            std::error_code ec;
            if (std::filesystem::remove(std::string(ROOT_PATH) + rel, ec)) {
                actividad::paso(fmt::format("menus/ports/borrando"_i18n, "/" + rel));
                if (esNro(rel)) nros.push_back("/" + rel);
            }
            for (size_t p = rel.rfind('/'); p != std::string::npos && p > 0; p = rel.rfind('/', p - 1)) carpetas.insert(rel.substr(0, p));
        }
        /* Su carpeta propia entera (switch/<app>, config/<app>): lo que la app
           creo al usarse (ajustes, cache, descargas) tambien se va. Solo si
           ninguna otra app ni el pack tiene algo adentro. */
        std::set<std::string> propias;
        for (const auto& rel : archivos) {
            const size_t a = rel.find('/');
            if (a == std::string::npos) continue;
            const size_t b = rel.find('/', a + 1);
            if (b == std::string::npos) continue;  // un archivo suelto en switch/: no tiene carpeta propia
            const std::string raiz = minusculas(rel.substr(0, a));
            if (raiz == "switch" || raiz == "config") propias.insert(rel.substr(0, b));
        }
        for (const auto& c : propias) {
            const std::string bajo = minusculas(c);
            bool ajena = false;
            for (const char* p : {"switch/.overlays", "switch/.packages", "switch/oqb-updater", "switch/aio-switch-updater", "switch/retroarch", "config/ultrahand", "config/tesla"})
                ajena = ajena || bajo == p;
            const std::string prefijo = bajo + "/";
            for (auto it = deOtras.lower_bound(prefijo); !ajena && it != deOtras.end() && it->rfind(prefijo, 0) == 0; ++it) ajena = true;
            if (ajena) continue;
            std::error_code ec;
            if (std::filesystem::remove_all(std::string(ROOT_PATH) + c, ec) > 0) actividad::paso(fmt::format("menus/ports/borrando"_i18n, "/" + c));
        }
        // Las carpetas que quedaron vacias, de la mas honda a la de arriba.
        std::vector<std::string> orden(carpetas.begin(), carpetas.end());
        std::sort(orden.begin(), orden.end(), [](const std::string& a, const std::string& b) { return std::count(a.begin(), a.end(), '/') > std::count(b.begin(), b.end(), '/'); });
        for (const auto& c : orden) {
            if (ports::carpetaQueSeQueda(c)) continue;
            std::error_code ec;
            if (std::filesystem::is_empty(std::string(ROOT_PATH) + c, ec) && !ec) std::filesystem::remove(std::string(ROOT_PATH) + c, ec);
        }
        // Sus accesos directos del menu HOME.
        for (const auto& n : nros) {
            const std::string archivo = n.substr(n.rfind('/') + 1);
            for (const auto& cand : util::nroCandidatePaths(archivo)) fwd::remove(cand);
            fwd::remove(n);
        }
        appUpdates::forgetInstalled(url);
        appUpdates::avisarInstalacion();
        progress.setStep(progress.getMax());
        return fmt::format("menus/apps/eliminada"_i18n, nombre);
    }

    void eliminar(const nlohmann::ordered_json& nxlinks, const std::string& nombre, const std::string& url)
    {
        VentanaAviso* d = new VentanaAviso(fmt::format("menus/apps/eliminar_pregunta"_i18n, nombre));
        d->addButton("menus/common/cancel"_i18n, [d](brls::View*) { d->close(); });
        d->addButton("menus/ports/eliminar"_i18n, [d, nxlinks, nombre, url](brls::View*) {
            d->close([nxlinks, nombre, url] {
                brls::StagedAppletFrame* frame = new MarcoEtapas();
                frame->setTitle(nombre);
                auto resultado = std::make_shared<std::string>();
                frame->addStage(new WorkerPage(frame, "menus/ports/eliminando"_i18n, [nxlinks, nombre, url, resultado]() {
                    *resultado = borrar(nxlinks, nombre, url);
                }));
                frame->addStage((new ConfirmPage_Deferred(frame, resultado))->returnToList());
                brls::Application::pushView(frame);
            });
        });
        d->setCancelable(true);
        d->peligro(1);
        d->open();
    }

    std::vector<std::pair<std::string, std::string>> enConflicto(const nlohmann::ordered_json& nxlinks, const std::string& url)
    {
        std::vector<std::pair<std::string, std::string>> out;
        const auto grupos = nxlinks.find("apps_conflictos");
        if (grupos == nxlinks.end() || !grupos->is_array()) return out;
        const auto lista = todas(nxlinks);
        auto urlDe = [&](const std::string& n) {
            for (const auto& [nn, u] : lista)
                if (nn == n) return u;
            return std::string();
        };
        std::string yo;
        for (const auto& [n, u] : lista)
            if (u == url) yo = n;
        if (yo.empty()) return out;
        for (const auto& g : *grupos) {
            if (!g.is_array()) continue;
            bool esta = false;
            for (const auto& n : g) esta = esta || (n.is_string() && n.get<std::string>() == yo);
            if (!esta) continue;
            for (const auto& n : g) {
                if (!n.is_string() || n.get<std::string>() == yo) continue;
                const std::string u = urlDe(n.get<std::string>());
                // Solo las que se pueden quitar de verdad (un instalador .nro no deja su menu en su lista).
                if (!u.empty() && !esNro(u) && u != url && sePuede(nxlinks, u) &&
                    std::find_if(out.begin(), out.end(), [&](const auto& x) { return x.second == u; }) == out.end())
                    out.emplace_back(n.get<std::string>(), u);
            }
        }
        return out;
    }
}  // namespace desinstalar
