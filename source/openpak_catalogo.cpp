#include "openpak_catalogo.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include <json.hpp>

namespace openpakCatalogo {

    namespace {
        using nlohmann::json;

        std::uint64_t aId(const std::string& s)
        {
            if (s.size() != 16) return 0;
            char* fin = nullptr;
            const std::uint64_t v = std::strtoull(s.c_str(), &fin, 16);
            return fin && *fin == '\0' ? v : 0;
        }
        std::string deId(std::uint64_t id)
        {
            char b[17];
            std::snprintf(b, sizeof(b), "%016llX", static_cast<unsigned long long>(id));
            return b;
        }
        std::string texto(const json& o, const char* clave)
        {
            const auto it = o.find(clave);
            return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
        }
        std::int64_t numero(const json& o, const char* clave)
        {
            const auto it = o.find(clave);
            return it != o.end() && it->is_number_integer() ? it->get<std::int64_t>() : 0;
        }
        Nivel nivelDe(const std::string& s)
        {
            if (s == "live") return Nivel::Funciona;
            if (s == "beta") return Nivel::Beta;
            if (s == "alpha") return Nivel::Alfa;
            if (s == "no-multiplayer") return Nivel::SinOnline;
            return Nivel::Pedido;
        }
        // Más alto es mejor. «Sin online» no compite: es un juego sin multijugador.
        int rango(int nivel)
        {
            switch (static_cast<Nivel>(nivel)) {
                case Nivel::Funciona: return 3;
                case Nivel::Beta: return 2;
                case Nivel::Alfa: return 1;
                default: return 0;
            }
        }
    }  // namespace

    int Titulo::hechas() const
    {
        return static_cast<int>(std::count_if(this->funciones.begin(), this->funciones.end(), [](const auto& f) { return f.second; }));
    }

    bool leerRespuesta(const std::string& s, std::vector<Titulo>& out)
    {
        out.clear();
        const json j = json::parse(s, nullptr, false);
        if (!j.is_object()) return false;
        const auto lista = j.find("titles");
        if (lista == j.end() || !lista->is_array()) return false;
        for (const auto& t : *lista) {
            if (!t.is_object() || texto(t, "console") != "Switch") continue;
            Titulo n;
            n.nombre = texto(t, "name");
            if (n.nombre.empty()) continue;
            n.nivel = nivelDe(texto(t, "status"));
            auto agregar = [&n](const std::string& id) {
                const std::uint64_t v = aId(id);
                if (v && std::find(n.ids.begin(), n.ids.end(), v) == n.ids.end()) n.ids.push_back(v);
            };
            agregar(texto(t, "title_id"));
            const std::string arte = texto(t, "art_url"), carpeta = "/titles/icon/";
            if (arte.compare(0, carpeta.size(), carpeta) == 0) n.icono = aId(arte.substr(carpeta.size()));
            if (const auto ids = t.find("title_ids"); ids != t.end() && ids->is_array())
                for (const auto& id : *ids)
                    if (id.is_string()) agregar(id.get<std::string>());
            if (const auto fs = t.find("features"); fs != t.end() && fs->is_array())
                for (const auto& f : *fs) {
                    if (!f.is_object() || texto(f, "label").empty()) continue;
                    const auto si = f.find("supported");
                    n.funciones.emplace_back(texto(f, "label"), si != f.end() && si->is_boolean() && si->get<bool>());
                }
            out.push_back(std::move(n));
        }
        return !out.empty();
    }

    std::string guardar(const std::vector<Titulo>& titulos, std::int64_t fecha)
    {
        json j = {{"v", 2}, {"fecha", fecha}, {"titulos", json::array()}};
        for (const auto& t : titulos) {
            json o = {{"n", t.nombre}, {"e", static_cast<int>(t.nivel)}, {"i", json::array()}, {"f", json::array()}};
            if (t.icono) o["a"] = deId(t.icono);
            for (const auto id : t.ids) o["i"].push_back(deId(id));
            for (const auto& f : t.funciones) o["f"].push_back(json::array({f.first, f.second}));
            j["titulos"].push_back(std::move(o));
        }
        return j.dump(-1, ' ', false, json::error_handler_t::replace);
    }

    bool leerGuardado(const std::string& s, std::vector<Titulo>& out, std::int64_t& fecha)
    {
        out.clear();
        fecha = 0;
        const json j = json::parse(s, nullptr, false);
        if (!j.is_object() || numero(j, "v") != 2) return false;
        const auto lista = j.find("titulos");
        if (lista == j.end() || !lista->is_array()) return false;
        for (const auto& o : *lista) {
            if (!o.is_object()) continue;
            Titulo t;
            t.nombre = texto(o, "n");
            t.icono = aId(texto(o, "a"));
            const auto e = numero(o, "e");
            t.nivel = e >= 0 && e <= static_cast<int>(Nivel::Pedido) ? static_cast<Nivel>(e) : Nivel::Pedido;
            if (const auto ids = o.find("i"); ids != o.end() && ids->is_array())
                for (const auto& id : *ids)
                    if (const auto v = id.is_string() ? aId(id.get<std::string>()) : 0) t.ids.push_back(v);
            if (const auto fs = o.find("f"); fs != o.end() && fs->is_array())
                for (const auto& f : *fs)
                    if (f.is_array() && f.size() == 2 && f[0].is_string() && f[1].is_boolean()) t.funciones.emplace_back(f[0].get<std::string>(), f[1].get<bool>());
            if (!t.nombre.empty()) out.push_back(std::move(t));
        }
        fecha = numero(j, "fecha");
        return !out.empty();
    }

    std::string guardarMarcas(const std::vector<Titulo>& titulos)
    {
        json j = json::object();
        for (const auto& t : titulos)
            if (!t.ids.empty()) j[deId(t.ids[0])] = json::array({static_cast<int>(t.nivel), t.hechas()});
        return j.dump();
    }

    bool leerMarcas(const std::string& s, Marcas& out)
    {
        out.clear();
        const json j = json::parse(s, nullptr, false);
        if (!j.is_object()) return false;
        for (const auto& [k, v] : j.items())
            if (const auto id = aId(k); id && v.is_array() && v.size() == 2 && v[0].is_number_integer() && v[1].is_number_integer())
                out[id] = {v[0].get<int>(), v[1].get<int>()};
        return !out.empty();
    }

    Cambio cambioDe(const Titulo& t, const Marcas& antes, Marca* previa)
    {
        if (antes.empty() || t.ids.empty()) return Cambio::Ninguno;
        const int ahora = rango(static_cast<int>(t.nivel));
        const auto it = antes.find(t.ids[0]);
        if (it == antes.end()) return ahora > 0 ? Cambio::Nuevo : Cambio::Ninguno;
        if (previa) *previa = it->second;
        const int era = rango(it->second.nivel);
        if (ahora != era) return ahora > era ? Cambio::Mejoro : Cambio::Empeoro;
        // Con el mismo estado, una función más es una mejora. Una menos no se avisa:
        // OpenPak reordena sus listas y eso no significa que algo dejó de andar.
        return ahora > 0 && t.hechas() > it->second.hechas ? Cambio::Mejoro : Cambio::Ninguno;
    }

    std::string estadoSwitch(const std::string& s)
    {
        const json j = json::parse(s, nullptr, false);
        if (!j.is_object()) return "";
        const auto redes = j.find("Networks");
        if (redes == j.end() || !redes->is_array()) return "";
        for (const auto& r : *redes)
            if (r.is_object() && texto(r, "ID") == "switch") {
                const std::string e = texto(r, "State");
                return e == "ok" || e == "partial" || e == "down" ? e : "";
            }
        return "";
    }

    int EnVivo::jugando() const
    {
        int n = 0;
        for (const auto& j : this->juegos) n += j.jugando;
        return n;
    }

    bool leerEnVivo(const std::string& s, EnVivo& out)
    {
        out = {};
        const json j = json::parse(s, nullptr, false);
        if (!j.is_object()) return false;
        const auto redes = j.find("Networks");
        if (redes == j.end() || !redes->is_array()) return false;
        // Si OpenPak avisa que su cuenta no es de fiar, no se muestra ninguna.
        const auto ok = j.find("CountsOK");
        if (ok != j.end() && ok->is_boolean() && !ok->get<bool>()) return true;
        const auto cantidad = [](const json& o) { return static_cast<int>(std::clamp<std::int64_t>(numero(o, "Players"), 0, 9999999)); };
        for (const auto& r : *redes) {
            if (!r.is_object() || texto(r, "ID") != "switch") continue;
            const auto c = r.find("Counted");
            if (c != r.end() && c->is_boolean() && c->get<bool>()) out.enLinea = cantidad(r);
        }
        if (const auto lista = j.find("Titles"); lista != j.end() && lista->is_array())
            for (const auto& o : *lista) {
                if (!o.is_object() || texto(o, "Console") != "Switch") continue;
                EnVivo::Juego n;
                n.nombre = texto(o, "Name");
                n.id = aId(texto(o, "ID"));
                n.jugando = cantidad(o);
                const std::string arte = texto(o, "Art"), carpeta = "/titles/icon/";
                if (arte.compare(0, carpeta.size(), carpeta) == 0) n.icono = aId(arte.substr(carpeta.size()));
                if (!n.nombre.empty() && n.jugando > 0) out.juegos.push_back(std::move(n));
            }
        std::stable_sort(out.juegos.begin(), out.juegos.end(), [](const auto& a, const auto& b) { return a.jugando > b.jugando; });
        return true;
    }

    void marcarSinOnline(EnVivo& v, const std::vector<Titulo>& catalogo)
    {
        const auto fuera = [&catalogo](const EnVivo::Juego& j) {
            return std::any_of(catalogo.begin(), catalogo.end(), [&j](const Titulo& t) {
                if (t.nivel != Nivel::SinOnline) return false;
                return std::any_of(t.ids.begin(), t.ids.end(), [&j](std::uint64_t id) { return id && (id == j.id || id == j.icono); });
            });
        };
        for (auto& j : v.juegos) j.conOnline = !fuera(j);
    }

    void quitarSinOnline(EnVivo& v)
    {
        v.juegos.erase(std::remove_if(v.juegos.begin(), v.juegos.end(), [](const auto& j) { return !j.conOnline; }), v.juegos.end());
    }

}  // namespace openpakCatalogo
