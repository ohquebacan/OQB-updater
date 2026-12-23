#include "pantalla_avance.hpp"

#include <algorithm>

#include "icono_carga.hpp"
#include "oqb_theme.hpp"

namespace {
    NVGcolor con(NVGcolor c, float alfa)
    {
        c.a *= alfa;
        return c;
    }
}  // namespace

void pantallaAvance::brillo(NVGcontext* vg, float x, float arriba, float ancho, float abajo, float cy, float alfa)
{
    NVGcolor dentro = oqb::acentoFuerte(), fuera = dentro;
    dentro.a = (oqb::oscuro() ? 0.055f : 0.05f) * alfa;
    fuera.a = 0.0f;
    nvgBeginPath(vg);
    nvgRect(vg, x, arriba, ancho, abajo - arriba);
    nvgFillPaint(vg, nvgRadialGradient(vg, x + ancho / 2.0f, cy, 20.0f, 420.0f, dentro, fuera));
    nvgFill(vg);
}

void pantallaAvance::trifuerza(NVGcontext* vg, float cx, float y, float t, float alfa)
{
    nvgSave(vg);
    nvgGlobalAlpha(vg, alfa);
    drawIconoCarga(vg, cx, y + 112.0f, t, 2.9f);
    nvgRestore(vg);
}

void pantallaAvance::barra(NVGcontext* vg, brls::FrameContext* ctx, float cx, float y, float alfa, float frac, const std::string& izq, const std::string& der, bool centrado)
{
    const float ancho = 900.0f, grueso = 30.0f, lx = cx - ancho / 2, by = y + 252.0f;
    frac = std::clamp(frac, 0.0f, 1.0f);
    int fuerte = nvgFindFont(vg, "bebas");
    if (fuerte < 0) fuerte = nvgCreateFont(vg, "bebas", "romfs:/fonts/BebasNeue-Regular.ttf");
    nvgFontFaceId(vg, fuerte >= 0 ? fuerte : ctx->fontStash->regular);
    nvgFontSize(vg, 68.0f);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, con(ctx->theme->textColor, alfa));
    nvgBeginPath(vg);
    nvgText(vg, cx, y + 210.0f, (std::to_string((int)(frac * 100.0f)) + "%").c_str(), nullptr);

    nvgBeginPath(vg);
    nvgRoundedRect(vg, lx, by, ancho, grueso, grueso / 2);
    nvgFillColor(vg, con(oqb::velo(36), alfa));
    nvgFill(vg);
    if (frac > 0.0f) {
        nvgBeginPath(vg);
        nvgRoundedRect(vg, lx, by, std::max(grueso, ancho * frac), grueso, grueso / 2);
        nvgFillColor(vg, con(oqb::acentoFuerte(), alfa));
        nvgFill(vg);
    }

    nvgFontFaceId(vg, ctx->fontStash->regular);
    nvgFontSize(vg, 18.0f);
    nvgFillColor(vg, con(ctx->theme->textColor, alfa));
    nvgTextAlign(vg, (centrado ? NVG_ALIGN_CENTER : NVG_ALIGN_LEFT) | NVG_ALIGN_MIDDLE);
    nvgBeginPath(vg);
    nvgText(vg, centrado ? cx : lx, by + 56.0f, izq.c_str(), nullptr);
    if (!der.empty()) {
        nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, con(ctx->theme->descriptionColor, alfa));
        nvgBeginPath(vg);
        nvgText(vg, lx + ancho, by + 56.0f, der.c_str(), nullptr);
    }
}
