#include "bloqueo.hpp"

#include <borealis.hpp>

#include "ventana_aviso.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    // El motivo escrito en el catalogo: un texto suelto o por idioma (si falta el de la consola, en espanol).
    std::string textoPropio(const nlohmann::ordered_json& v)
    {
        if (v.is_string()) return v.get<std::string>();
        if (!v.is_object()) return "";
        const std::string loc = i18n::getCurrentLocale().substr(0, 2);
        for (const std::string& idioma : {loc, std::string("es")}) {
            const auto t = v.find(idioma);
            if (t != v.end() && t->is_string() && !t->get<std::string>().empty()) return t->get<std::string>();
        }
        return "";
    }

}  // namespace

namespace bloqueo {

    Bloqueo de(const nlohmann::ordered_json& nxlinks, const char* seccion, const std::string& nombre)
    {
        if (!nxlinks.is_object()) return {};
        const auto todas = nxlinks.find("bloqueadas");
        if (todas == nxlinks.end() || !todas->is_object()) return {};
        const auto sec = todas->find(seccion);
        if (sec == todas->end() || !sec->is_object()) return {};
        const auto v = sec->find(nombre);
        // false o null: escrita, pero sin bloquear.
        if (v == sec->end() || v->is_null() || (v->is_boolean() && !v->get<bool>())) return {};

        const std::string t = textoPropio(*v);
        if (t == "mantenimiento") return {"menus/bloqueo/mantenimiento"_i18n, "menus/bloqueo/por_mantenimiento"_i18n};
        if (t == "firmware") return {"menus/bloqueo/no_disponible"_i18n, "menus/bloqueo/por_firmware"_i18n};
        if (t == "problema") return {"menus/bloqueo/no_disponible"_i18n, "menus/bloqueo/por_problema"_i18n};
        // Una sola palabra es una clave mal escrita o de una version mas nueva, no un motivo.
        return {"menus/bloqueo/no_disponible"_i18n, t.find(' ') == std::string::npos ? "menus/bloqueo/por_general"_i18n : t};
    }

    Bloqueo deApp(const nlohmann::ordered_json& nxlinks, const std::string& url)
    {
        if (!nxlinks.is_object() || url.empty() || !nxlinks.contains("bloqueadas")) return {};
        const auto apps = nxlinks.find("apps"), todas = nxlinks.find("bloqueadas");
        if (apps == nxlinks.end() || !apps->is_object() || !todas->is_object()) return {};
        const auto sec = todas->find("apps");
        if (sec == todas->end() || !sec->is_object()) return {};
        for (const auto& [nombre, motivo] : sec->items()) {
            const auto u = apps->find(nombre);
            if (u != apps->end() && u->is_string() && u->get<std::string>() == url)
                if (Bloqueo b = de(nxlinks, "apps", nombre)) return b;
        }
        return {};
    }

    void avisar(const std::string& nombre, const Bloqueo& b)
    {
        VentanaAviso* d = new VentanaAviso(nombre + "\n\n" + b.motivo + " " + "menus/bloqueo/por_ahora"_i18n);
        d->addButton("menus/common/ok"_i18n, [d](brls::View*) { d->close(); });
        d->setCancelable(true);
        d->open();
    }

}  // namespace bloqueo
