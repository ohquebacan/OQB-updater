#!/usr/bin/env python3
"""Prueba el acople de Nexus y OpenPak con las funciones reales sobre una SD simulada.
Saca de source/ las funciones que tocan los archivos de arranque y las corre en un
contenedor Linux, donde /atmosphere y /config son de mentira.
  python3 pruebas/acople_sim.py"""
import os, re, subprocess
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ox, nx, ac = (open(f'{R}/source/{f}.cpp').read() for f in ('openpak_oqb', 'nexus_tab', 'acople'))

def func(s, firma):
    i = s.index(firma)
    j = s.index('{', i); n = 0
    for k in range(j, len(s)):
        n += {'{': 1, '}': -1}.get(s[k], 0)
        if n == 0: return s[i:k + 1] + '\n'

def consts(s, nombres):
    return ''.join(re.search(r'^ *(constexpr const char\*?|const char\* const|constexpr size_t) %s\b.*?;' % n, s, re.M | re.S).group(0) + '\n' for n in nombres)

A = 'namespace acople { bool espera(const std::string& ruta) { return ruta == "/atmosphere/package3" || ruta == "/atmosphere/stratosphere.romfs"; }\n' + \
    ''.join(func(ac, f) for f in ('std::string vigente(', 'static bool copiar(', 'bool respaldar(', 'bool deshacer(', 'std::string tomarError(')) + '}\n'
# La red de OpenPak: activar() de verdad habla con la consola y con internet; aqui deja lo mismo en la SD.
RED = '''int oqb_lado_emummc = 1, activaciones = 0; std::string fallaActivar;
int nivelLado() { return 2; }
''' + func(ox, 'std::string marcaLado()') + '''
void activar() { error.clear(); ++activaciones; if (!fallaActivar.empty()) { error = fallaActivar; return; } poner(oqb_lado_emummc ? "/atmosphere/hosts/emummc.txt" : "/atmosphere/hosts/sysmmc.txt", "openpak"); poner("/atmosphere/exefs_patches_emummc/openpak_x/1.ips", "p"); poner(marcaLado(), ""); }
bool openpak_enabled() { return leer(oqb_lado_emummc ? "/atmosphere/hosts/emummc.txt" : "/atmosphere/hosts/sysmmc.txt") == "openpak"; }
'''
AP = 'namespace acople {\n' + func(ac, 'void ponerOpenPak(').replace('i18n::getStr', 'textoSim') + '}\n'
O = 'namespace openpakOqb { struct Reponer { bool tenia=false,puede=false; bool red=false,redOtra=false; std::string motivo; std::vector<std::pair<std::string,std::string>> urls; };\n' + \
    consts(ox, ['PACKAGE3', 'FUSEE', 'HOC_KIP', 'RESPALDO', 'RESPALDO_REG', 'HOC_AJUSTES', 'PISADOS']) + \
    'std::string error; std::vector<std::string> notas; bool parchesMirados=false; std::atomic<int> fase{0};\n' + RED + \
    ''.join(func(ox, f) for f in ('void terminar()', 'void instalarAtmosphere(', 'void olvidarRespaldo()', 'void apartarRespaldo(', 'void recuperarRespaldo(', 'std::string reponer(const Reponer', 'std::string reponerRed(', 'bool apagadoEnLaOtra(', 'void quitarAtmosphere()')) + '}\n'
volver = func(nx, 'frame->addStage(new WorkerPage(frame, "menus/nexus/volver_trabajando"_i18n, [reg]() ')
volver = 'void volverSim() { const auto reg = registro();' + volver[volver.index('{') + 1:]
N = consts(nx, ['REGISTRO', 'RESPALDO', 'INI', 'NRO', 'OVL', 'FUSEE', 'HOC_KIP', 'EXOSPHERE', 'ZIP_OC', 'RESPALDO_OPENPAK', 'PISADOS', 'SYS_ICON', 'SYS_ICON_RESPALDO', 'KIP_NEXUS', 'LINEA_KIP_NEXUS', 'TABLA_HOC']) + \
    ''.join(func(nx, f) for f in ('bool pasarAjustesHoc(const std::string& desde', 'std::string leerTodo(const std::string& ruta, size_t', 'std::string recortar(', 'bool esLineaUsb(', 'bool iniTieneUsb()', 'bool ponerUsbEnIni(', 'bool ponerLoaderEnHekate(', 'std::string claveDe(', 'bool packConOverclock()', 'nlohmann::ordered_json registro()', 'void apartarSysIcon(', 'void reponerSysIcon()', 'void extraerNexus(')) + volver
N = N.replace('size_t ultimos = 0', 'size_t ultimos')
NT = ''.join(func(nx, f) for f in ('bool NexusTab::instalado()', 'bool NexusTab::conOverclock()', 'bool NexusTab::pasarAjustesHoc(', 'std::string NexusTab::reponer('))

cpp = open(f'{R}/pruebas/acople_base.hpp').read() + A + 'namespace openpakOqb { struct Reponer; void olvidarRespaldo(); void apartarRespaldo(const std::string&); void recuperarRespaldo(const std::string&); }\nnamespace {\n' + 'std::string leerTodo(const std::string&, size_t ultimos = 0);\n' + N + '}\n' + NT + O + AP + open(f'{R}/pruebas/acople_casos.hpp').read()
os.makedirs(f'{R}/build-prueba', exist_ok=True)
open(f'{R}/build-prueba/sim.cpp', 'w').write(cpp)
subprocess.run(['docker', 'run', '--rm', '-v', f'{R}:/r:ro', 'devkitpro/devkita64:20260219', 'sh', '-c',
                'g++ -std=c++2a -O1 -w -I/r/include/vendor -I/r/lib/borealis/library/include/borealis/extern/nlohmann /r/build-prueba/sim.cpp -o /sim -lstdc++fs && /sim'], check=True)
