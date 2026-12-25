# A versão do painel é a do projeto (VERSION do waveOD), a mesma do waveod: vai no firmware para a tela "Sobre".
# The panel also takes sources from waveOD's tree: WAVEOD_DIR, else ../../waveod.
Import("env")
import os
waveod = os.environ.get("WAVEOD_DIR") or os.path.join(env["PROJECT_DIR"], "..", "..", "waveod")
path = os.path.join(waveod, "VERSION")
version = open(path).read().strip() if os.path.exists(path) else "dev"
env.Append(CPPDEFINES=[("PANEL_VERSION", env.StringifyMacro(version))])
env.Append(CPPPATH=[os.path.abspath(os.path.join(waveod, "src"))])
