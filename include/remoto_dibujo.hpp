#pragma once

#include <fmt/format.h>

#include <functional>
#include <map>
#include <string>

#include "oqb_theme.hpp"
#include "vista_oqb.hpp"

/* Los dibujos que comparten las pantallas de Juego remoto. */
namespace remoto {

    constexpr uint32_t AZUL = 0x2f9bff, GRIS = 0x8f9bb0;

    inline std::string t(const std::string& clave) { return brls::i18n::getStr("menus/remoto/" + clave); }

    inline NVGcolor celeste() { return oqb::oscuro() ? nvgRGB(108, 196, 255) : nvgRGB(18, 96, 158); }

    inline NVGcolor tono(const vista::Pincel& p, uint32_t c, float a = 1.0f) { return nvgRGBAf(((c >> 16) & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f, a * p.alfa); }

    // Una imagen de romfs:/remoto, cargada una vez por sesión; <= 0 si no se pudo.
    inline int textura(NVGcontext* vg, const std::string& archivo, int opciones = 0)
    {
        static std::map<std::string, int> cache;
        auto it = cache.find(archivo);
        if (it == cache.end()) it = cache.emplace(archivo, nvgCreateImage(vg, ("romfs:/remoto/" + archivo).c_str(), opciones)).first;
        return it->second;
    }

    // Dibuja un PNG. `tinte` lo multiplica: sirve para oscurecer uno blanco.
    inline void imagen(const vista::Pincel& p, const std::string& nombre, float x, float y, float w, float h, NVGcolor tinte = nvgRGB(255, 255, 255))
    {
        const int id = textura(p.vg, nombre + ".png");
        if (id <= 0) return;
        NVGpaint pintura = nvgImagePattern(p.vg, x, y, w, h, 0, id, p.alfa);
        tinte.a = p.alfa;
        pintura.innerColor = pintura.outerColor = tinte;
        nvgBeginPath(p.vg);
        nvgRect(p.vg, x, y, w, h);
        nvgFillPaint(p.vg, pintura);
        nvgFill(p.vg);
    }

    // Un texto con otra letra (títulos en Upheaval, lo grande en Bebas).
    inline void conLetra(const vista::Pincel& p, int letra, float espacio, const std::function<void()>& escribir)
    {
        const int regular = brls::Application::getFontStash()->regular;
        nvgFontFaceId(p.vg, letra >= 0 ? letra : regular);
        nvgTextLetterSpacing(p.vg, espacio);
        escribir();
        nvgTextLetterSpacing(p.vg, 0.0f);
        nvgFontFaceId(p.vg, regular);
    }

    inline void tarjeta(const vista::Pincel& p, float x, float y, float w, float h, float r)
    {
        p.rect(x, y, w, h, r, vista::Pincel::suave(oqb::tarjeta(), p.alfa));
        p.borde(x, y, w, h, r, vista::Pincel::suave(oqb::velo(40), p.alfa), 1.0f);
    }

    // La ficha grande, con el degradado de la sección y un brillo; en gris si no está viva.
    inline void ficha(const vista::Pincel& p, float x, float y, float w, float h, bool viva, float brilloX, float brilloY, float brilloR)
    {
        const uint32_t c = viva ? AZUL : GRIS;
        p.rect(x, y, w, h, 20.0f, vista::Pincel::suave(oqb::tarjeta(), p.alfa));
        nvgBeginPath(p.vg);
        nvgRoundedRect(p.vg, x, y, w, h, 20.0f);
        nvgFillPaint(p.vg, nvgLinearGradient(p.vg, x, y, x + w, y + h, tono(p, c, viva ? 0.40f : 0.16f), tono(p, c, viva ? 0.08f : 0.04f)));
        nvgFill(p.vg);
        if (viva) {
            nvgFillPaint(p.vg, nvgRadialGradient(p.vg, brilloX, brilloY, 0.0f, brilloR, tono(p, AZUL, 0.50f), tono(p, AZUL, 0.0f)));
            nvgFill(p.vg);
        }
        p.borde(x, y, w, h, 20.0f, viva ? vista::Pincel::suave(celeste(), p.alfa * 0.75f) : tono(p, GRIS, 0.35f), 2.0f);
    }

    // Lo elegido: borde del tema con un brillo alrededor.
    inline void elegido(const vista::Pincel& p, float x, float y, float w, float h, float r)
    {
        nvgBeginPath(p.vg);
        nvgRect(p.vg, x - 16.0f, y - 16.0f, w + 32.0f, h + 32.0f);
        nvgRoundedRect(p.vg, x, y, w, h, r);
        nvgPathWinding(p.vg, NVG_HOLE);
        nvgFillPaint(p.vg, nvgBoxGradient(p.vg, x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, r + 2.0f, 16.0f, vista::Pincel::suave(p.acento, 0.40f), vista::Pincel::suave(p.acento, 0.0f)));
        nvgFill(p.vg);
        p.borde(x, y, w, h, r, p.acento, 3.0f);
    }

}  // namespace remoto
