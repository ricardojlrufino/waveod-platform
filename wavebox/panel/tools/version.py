# A versão do painel é a do projeto (../../VERSION), a mesma do waveod: vai no firmware para a tela "Sobre".
Import("env")
import os
path = os.path.join(env["PROJECT_DIR"], "..", "..", "VERSION")
version = open(path).read().strip() if os.path.exists(path) else "dev"
env.Append(CPPDEFINES=[("PANEL_VERSION", env.StringifyMacro(version))])
