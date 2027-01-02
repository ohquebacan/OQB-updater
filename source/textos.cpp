#include "textos.hpp"

#include <algorithm>
#include <borealis.hpp>
#include <unordered_map>
#include <utility>
#include <vector>

#include "fs.hpp"
#include "hekate_idioma.hpp"

namespace {

    struct Tabla {
        std::unordered_map<std::string, std::string> frases;
        std::vector<std::pair<std::string, std::string>> partes;  // de la más larga a la más corta

        Tabla()
        {
            const std::string loc = textos::idioma();
            if (loc == "es") return;
            const nlohmann::ordered_json j = fs::parseJsonFile(loc == "pt" ? "romfs:/textos/pt.json" : "romfs:/textos/en.json");
            if (!j.is_object()) return;
            if (const auto f = j.find("frases"); f != j.end() && f->is_object())
                for (const auto& [es, v] : f->items())
                    if (v.is_string()) this->frases[es] = v.get<std::string>();
            if (const auto p = j.find("partes"); p != j.end() && p->is_object())
                for (const auto& [es, v] : p->items())
                    if (v.is_string() && !es.empty()) this->partes.emplace_back(es, v.get<std::string>());
            std::stable_sort(this->partes.begin(), this->partes.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
        }
    };

    // El idioma no cambia con la app abierta: se lee una vez, al usarla.
    const Tabla& tabla()
    {
        static const Tabla t;
        return t;
    }

}  // namespace

namespace textos {

    std::string idioma()
    {
        const std::string& app = hekateIdioma::idiomaApp();
        return (app.empty() ? brls::i18n::getCurrentLocale() : app).substr(0, 2);
    }

    std::string catalogo(const std::string& es)
    {
        const auto& f = tabla().frases;
        const auto it = f.find(es);
        return it == f.end() ? es : it->second;
    }

    std::string aviso(const std::string& es)
    {
        const auto& partes = tabla().partes;
        if (partes.empty()) return es;
        std::string out;
        for (size_t i = 0; i < es.size();) {
            const auto p = std::find_if(partes.begin(), partes.end(), [&](const auto& x) { return es.compare(i, x.first.size(), x.first) == 0; });
            if (p == partes.end()) {
                out += es[i++];
                continue;
            }
            out += p->second;
            i += p->first.size();
        }
        return out;
    }

}  // namespace textos
