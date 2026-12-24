const std::string P3 = "/atmosphere/package3", RO = "/atmosphere/stratosphere.romfs", FU = "/bootloader/payloads/fusee.bin", HO = "/atmosphere/kips/hoc.kip", LO = "/atmosphere/kips/nexus-loader.kip", EX = "/atmosphere/exosphere.bin";
int bien = 0, mal = 0;
void ok(bool v, const std::string& q) { if (v) ++bien; else { ++mal; std::cout << "  MAL: " << q << "\n"; } }
std::string de(const std::string& p) { std::string s = existe(p) ? leer(p) : "-"; if (s.rfind("KIP ", 0) == 0) s = s.substr(4, s.find(';') - 4); return s; }
std::string aj() { std::string s = leer(HO); auto i = s.find("CUST"); return i == std::string::npos ? "" : s.substr(i + 12, 4); }
void reinicia() { for (auto& p : {P3, RO}) if (existe(p + ".aio")) { sf::remove(p); sf::rename(p + ".aio", p); } }
// Todo lo de arranque, del mismo origen.
void todo(const std::string& q, const std::string& o, bool oc, const std::string& loader) {
    reinicia();
    for (auto& p : {P3, RO, FU}) ok(de(p) == o, q + ": " + p + " es de " + de(p) + " y no de " + o);
    ok(de(LO) == loader, q + ": loader " + de(LO) + " y no " + loader);
    if (oc) { ok(de(HO) == o, q + ": hoc.kip " + de(HO) + " y no " + o); ok(aj() == "MIOS", q + ": se perdieron los ajustes de overclock"); }
    else ok(!existe(HO), q + ": sobra hoc.kip");
    ok(!existe("/nexus-oc") && !existe(CUSTOM_FILENAME) && !existe("/config/aio-switch-updater/openpak/hoc-ajustes.kip"), q + ": quedaron temporales");
}
std::map<std::string, std::string> atm(const std::string& o, bool oc, bool nexus) { std::map<std::string, std::string> m{{P3, o}, {RO, o}, {FU, o}}; if (oc) m[HO] = hoc(o, "FABR"); if (nexus) m[LO] = o; return m; }
openpakOqb::Reponer planO; NexusTab::Reponer planN{"nexus", "v2"};
void ponerPack(const std::string& o, bool oc) {
    poner(CUSTOM_FILENAME, o); extract::extract(CUSTOM_FILENAME, "/", false); sf::remove(CUSTOM_FILENAME);
    if (oc) { std::string s = leer(HO); s.replace(s.find("CUST") + 12, 4, "MIOS"); poner(HO, s); }  // el usuario los ajusta
    poner(HEKATE_IPL_PATH, std::string("[config]\n\n[EMUNAND CFW]\nfss0=atmosphere/package3\n") + (oc ? "kip1=atmosphere/kips/hoc.kip\n" : "")); poner(INI, "[atmosphere]\n");
    packActual = oc ? "P-OC-1.zip" : "P-1.zip"; openpakOqb::olvidarRespaldo();
}
void limpia(bool oc) {
    for (auto p : {"/atmosphere", "/config", "/bootloader", "/switch", "/nexus-oc"}) sf::remove_all(p);
    fallaBajar = fallaExtraer = cancelaBajar = ""; zips.clear(); planO.urls.clear();
    for (auto o : {"pack1", "pack2"}) zips[o] = atm(o, oc, false);
    zips["nexus"] = atm("nexus", false, true); zips["nexus"]["/nexus-oc" + HO] = hoc("nexus", "FABR"); zips["nexus"]["/nexus-oc" + EX] = "nexus";
    for (std::string v : {"normal", "oc", "nexus", "nexus-oc"}) { zips["op-" + v] = atm("op-" + v, v.find("oc") != std::string::npos, v[0] == 'n' && v[1] == 'e'); planO.urls.push_back({v, "op-" + v}); }
    ProgressEvent::instance() = {}; ponerPack("pack1", oc); reinicia();
}
void nexus() { long s; util::downloadArchive("nexus", contentType::custom, s); extraerNexus("nexus", "v2", std::make_shared<std::string>()); }
int main() {
    for (bool oc : {false, true}) {
        const std::string c = oc ? "OC " : "", base = oc ? "op-oc" : "op-normal", on = oc ? "op-nexus-oc" : "op-nexus";
        auto conOpenPak = [&] { limpia(oc); openpakOqb::instalarAtmosphere(base); todo(c + "OpenPak sobre el pack", base, oc, "-"); };
        conOpenPak(); nexus(); ok(openpakOqb::reponer(planO).empty(), "acople sin error"); todo(c + "Nexus conservando OpenPak", on, oc, on);
        ok(NexusTab::instalado() && leer(HEKATE_IPL_PATH).find("nexus-loader") != std::string::npos, c + "Nexus activo");
        openpakOqb::quitarAtmosphere(); todo(c + "  y quitar OpenPak", "nexus", oc, "nexus");
        volverSim(); todo(c + "  y quitar Nexus: vuelve OpenPak del pack", base, oc, "-");
        openpakOqb::quitarAtmosphere(); todo(c + "  y quitar OpenPak: pack limpio", "pack1", oc, "-");
        conOpenPak(); nexus(); todo(c + "Nexus sin OpenPak", "nexus", oc, "nexus"); openpakOqb::instalarAtmosphere(on); todo(c + "  paso 1 después", on, oc, on); openpakOqb::quitarAtmosphere(); todo(c + "  y quitarlo", "nexus", oc, "nexus");
        conOpenPak(); nexus(); openpakOqb::reponer(planO); reinicia(); nexus(); openpakOqb::reponer(planO); todo(c + "actualizar Nexus con OpenPak", on, oc, on); openpakOqb::quitarAtmosphere(); todo(c + "  y quitar OpenPak", "nexus", oc, "nexus"); volverSim(); todo(c + "  y quitar Nexus", base, oc, "-");
        for (int f = 0; f < 3; ++f) { conOpenPak(); nexus(); (f == 0 ? fallaBajar : f == 1 ? cancelaBajar : fallaExtraer) = on; const std::string e = openpakOqb::reponer(planO); ok(!e.empty(), c + "el fallo se dice"); ok(ProgressEvent::instance().getStatusCode() == 0 && !ProgressEvent::instance().getInterupt(), c + "se puede seguir"); todo(c + "OpenPak falla " + std::to_string(f) + ": queda Nexus entero", "nexus", oc, "nexus"); volverSim(); todo(c + "  y quitar Nexus", base, oc, "-"); }
        auto conLosDos = [&] { conOpenPak(); nexus(); openpakOqb::reponer(planO); reinicia(); ponerPack("pack2", oc); };
        conLosDos(); ok(NexusTab::reponer(planN).empty(), "nexus tras pack"); openpakOqb::reponer(planO); todo(c + "pack nuevo conservando los dos", on, oc, on); openpakOqb::quitarAtmosphere(); todo(c + "  y quitar OpenPak", "nexus", oc, "nexus"); volverSim(); todo(c + "  y quitar Nexus: pack nuevo, no el viejo", "pack2", oc, "-");
        conLosDos(); openpakOqb::reponer(planO); reinicia(); ok(de(P3) == base && de(RO) == base, c + "pack nuevo solo con OpenPak: " + de(P3));
        for (int f = 0; f < 3; ++f) { conLosDos(); (f == 0 ? fallaBajar : f == 1 ? cancelaBajar : fallaExtraer) = "nexus"; ok(!NexusTab::reponer(planN).empty(), c + "fallo de Nexus dicho"); if (f == 2) { ok(!NexusTab::instalado(), c + "Nexus apagado"); ok(!existe(LO), c + "sin loader"); } reinicia(); ok(de(P3) == "pack2" && de(RO) == "pack2" && de(FU) == "pack2" && (!oc || de(HO) == "pack2"), c + "Nexus falla " + std::to_string(f) + " tras el pack: " + de(P3) + "/" + de(RO) + "/" + de(FU) + "/" + de(HO)); }
    }
    std::cout << bien << " bien, " << mal << " mal\n"; return mal != 0;
}
