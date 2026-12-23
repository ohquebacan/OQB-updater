#include "texto_marcado.hpp"

#include <algorithm>

namespace marcado {

    std::string cortar(NVGcontext* vg, const std::string& texto, float ancho)
    {
        if (nvgTextBounds(vg, 0, 0, texto.c_str(), nullptr, nullptr) <= ancho) return texto;
        std::string s = texto;
        while (!s.empty()) {
            do s.pop_back();
            while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80);  // caracter entero
            if (!s.empty()) s.pop_back();
            const std::string prueba = s + "…";
            if (nvgTextBounds(vg, 0, 0, prueba.c_str(), nullptr, nullptr) <= ancho) return prueba;
        }
        return "…";
    }

    std::string sinMarcas(std::string t)
    {
        t.erase(std::remove_if(t.begin(), t.end(), [](char c) { return c == '<' || c == '>'; }), t.end());
        return t;
    }

    // Dibuja los trozos desde x (el tamaño ya esta puesto) y devuelve lo que ocupan.
    float dibujarTrozos(NVGcontext* vg, float x, float cy, const Trozos& trozos, NVGcolor color, NVGcolor marca)
    {
        const float inicio = x;
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        for (const auto& [t, marcado] : trozos) {
            nvgFillColor(vg, marcado ? marca : color);
            nvgBeginPath(vg);
            nvgText(vg, x, cy, t.c_str(), nullptr);
            x += nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr);
        }
        return x - inicio;
    }

    Trozos partirMarcas(const std::string& texto)
    {
        Trozos out;
        bool marcado = false;
        std::string t;
        for (const char c : texto) {
            if (c != '<' && c != '>') {
                t += c;
                continue;
            }
            if (!t.empty()) out.emplace_back(t, marcado);
            t.clear();
            marcado = c == '<';
        }
        if (!t.empty()) out.emplace_back(t, marcado);
        return out;
    }

    // Una linea. Si no entra, se corta y va sin marcas.
    void lineaMarcada(NVGcontext* vg, float x, float cy, const std::string& texto, float ancho, NVGcolor color, NVGcolor marca, bool centrada)
    {
        const std::string limpio = sinMarcas(texto);
        const float w = nvgTextBounds(vg, 0, 0, limpio.c_str(), nullptr, nullptr);
        const Trozos trozos = w <= ancho ? partirMarcas(texto) : Trozos{{cortar(vg, limpio, ancho), false}};
        dibujarTrozos(vg, centrada ? x - std::min(w, ancho) / 2 : x, cy, trozos, color, marca);
    }

    std::vector<Trozos> renglones(NVGcontext* vg, const std::string& texto, float ancho)
    {
        const float espacio = nvgTextBounds(vg, 0, 0, "a a", nullptr, nullptr) - nvgTextBounds(vg, 0, 0, "aa", nullptr, nullptr);
        std::vector<Trozos> out;
        Trozos linea;
        float w = 0.0f;
        bool marcado = false;
        size_t i = 0;
        while (i < texto.size()) {
            // Una palabra: puede tener una parte marcada y otra no ("40>?").
            Trozos palabra;
            std::string t;
            float wp = 0.0f;
            const auto cerrar = [&] {
                if (t.empty()) return;
                wp += nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr);
                palabra.emplace_back(t, marcado);
                t.clear();
            };
            for (; i < texto.size() && texto[i] != ' '; ++i) {
                if (texto[i] == '<' || texto[i] == '>') {
                    cerrar();
                    marcado = texto[i] == '<';
                }
                else t += texto[i];
            }
            cerrar();
            while (i < texto.size() && texto[i] == ' ') ++i;
            if (palabra.empty()) continue;
            if (!linea.empty() && w + espacio + wp > ancho) {
                out.push_back(std::move(linea));
                linea.clear();
                w = 0.0f;
            }
            if (!linea.empty()) {
                linea.back().first += " ";
                w += espacio;
            }
            w += wp;
            linea.insert(linea.end(), palabra.begin(), palabra.end());
        }
        if (!linea.empty()) out.push_back(std::move(linea));
        return out;
    }

    float parrafoMarcado(NVGcontext* vg, float x, float y, float ancho, float altoLinea, const std::string& texto, NVGcolor color, NVGcolor marca, bool dibujar)
    {
        const std::vector<Trozos> filas = renglones(vg, texto, ancho);
        for (size_t i = 0; dibujar && i < filas.size(); ++i) dibujarTrozos(vg, x, y + altoLinea * (i + 0.5f), filas[i], color, marca);
        return altoLinea * filas.size();
    }

    void linea(NVGcontext* vg, float x, float cy, const std::string& texto, float tam, float ancho, NVGcolor color, NVGcolor marca)
    {
        nvgFontSize(vg, tam);
        const float w = nvgTextBounds(vg, 0, 0, sinMarcas(texto).c_str(), nullptr, nullptr);
        if (w > ancho) nvgFontSize(vg, std::max(tam * 0.75f, tam * ancho / w));
        lineaMarcada(vg, x, cy, texto, ancho, color, marca);
    }

}  // namespace marcado
