#!/usr/bin/env python3
"""🏁 Trae la versión nueva del código en el que se basa Cece Gigant Model Fast Motor (de quién es: nucleo/AVISOS.md).

  python scripts/fast_al_dia.py --repo <Cece> --motor <su clon, con toda la historia> [--dias 2] [--commit SHA]

Mira el último cambio de su rama principal que lleve al menos --dias publicado (lo malo que se cuela en un proyecto suele verse en los
primeros días), le pone encima lo que Cece le añade (cmake/fast/fast.patch) y lo deja apuntado en el repositorio: el commit, el parche y
el número de versión.  No sube nada: eso lo hace .github/workflows/fast-al-dia.yml, después de pasar todas las pruebas.

Escribe en la última línea qué ha pasado:
  igual           no hay nada nuevo en su motor
  listo VERSION   hecho: a probarlo
  a-mano MOTIVO   hay algo que tiene que mirar una persona (no encaja, trae dependencias nuevas, toca la red o abre programas…)
"""
import argparse, pathlib, re, subprocess, sys

RIESGO = [  # (lo que un motor de inferencia no necesita: si aparece en lo nuevo, que lo mire alguien)
    (r"std::process|Command::new|CreateProcess|ShellExecute|WinExec|\bexecv|\bsystem\s*\(", "abre otros programas"),
    (r"std::net|TcpStream|TcpListener|UdpSocket|reqwest|ureq|hyper::|tungstenite|WinHttp|InternetOpen|\bsocket\s*\(", "usa la red"),
    (r"LoadLibrary|dlopen|libloading", "carga bibliotecas"),
    (r"RegOpenKey|RegSetValue|CreateRemoteThread|VirtualAllocEx|WriteProcessMemory|SetWindowsHook", "toca otras partes del sistema"),
    (r"remove_dir_all|remove_file|DeleteFile", "borra archivos"),
    (r"HF_TOKEN|API_KEY|SECRET|\.ssh|id_rsa|APPDATA|HOME", "mira claves o carpetas del usuario"),
    (r"[A-Za-z0-9+/]{200,}={0,2}", "trae datos cifrados o en base64"),
]
FIJOS = re.compile(r"(^|/)(Cargo\.toml|Cargo\.lock|build\.rs|rust-toolchain(\.toml)?|\.cargo/.*|LICENSE.*)$")


def git(donde, *a, mal=True):
    r = subprocess.run(["git", "-C", str(donde), "-c", "core.autocrlf=false", *a], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if mal and r.returncode:
        raise SystemExit(f"git {' '.join(a)}: {r.stderr.strip()}")
    return r


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--repo", required=True, type=pathlib.Path)
    p.add_argument("--motor", required=True, type=pathlib.Path)
    p.add_argument("--dias", type=float, default=2)
    p.add_argument("--commit", default="")
    a = p.parse_args()

    cm = a.repo / "CMakeLists.txt"
    actual = re.search(r"set\(CECE_FAST_COMMIT ([0-9a-f]{40})\)", cm.read_text(encoding="utf-8")).group(1)
    nuevo = a.commit or git(a.motor, "rev-list", "-1", "--first-parent", f"--before={int(a.dias * 24)} hours ago", "origin/main").stdout.strip()
    if not re.fullmatch(r"[0-9a-f]{40}", nuevo) or nuevo == actual or git(a.motor, "merge-base", "--is-ancestor", nuevo, actual, mal=False).returncode == 0:
        return "igual"
    if git(a.motor, "merge-base", "--is-ancestor", actual, nuevo, mal=False).returncode:
        return f"a-mano {nuevo[:7]}: su historia ha cambiado (el commit que usa Cece ya no está en ella)"

    # --- qué trae, solo en lo que Cece compila
    tocados = [x.split("\t") for x in git(a.motor, "diff", "--numstat", "--no-renames", actual, nuevo, "--", "engine", "LICENSE").stdout.splitlines()]
    if not tocados:
        return "igual"
    print(f"{actual[:7]} → {nuevo[:7]}: {len(tocados)} archivos")
    print(git(a.motor, "log", "--oneline", "--first-parent", f"{actual}..{nuevo}", "--", "engine").stdout)
    if fijos := [t[2] for t in tocados if FIJOS.search(t[2])]:
        return f"a-mano {nuevo[:7]}: cambia {', '.join(fijos)}"
    if raros := [t[2] for t in tocados if t[0] == "-"]:
        return f"a-mano {nuevo[:7]}: trae archivos que no son texto ({', '.join(raros[:4])})"
    donde = ""
    for l in git(a.motor, "diff", "--no-renames", "-U0", actual, nuevo, "--", "engine").stdout.splitlines():
        if l.startswith("+++ b/"):
            donde = l[6:]
        elif l.startswith("+"):
            for r, que in RIESGO:
                if re.search(r, l):
                    return f"a-mano {nuevo[:7]}: {que} ({donde}: {l[1:].strip()[:120]})"

    # --- lo de Cece, encima
    parche = a.repo / "cmake" / "fast" / "fast.patch"
    git(a.motor, "checkout", "-q", "--force", "--detach", nuevo)
    git(a.motor, "clean", "-fdqx", "engine")
    r = git(a.motor, "apply", "--3way", "--whitespace=nowarn", str(parche.resolve()), mal=False)
    chocan = git(a.motor, "diff", "--name-only", "--diff-filter=U", mal=False).stdout.split()
    if r.returncode or chocan:
        motivo = ", ".join(chocan) or (r.stderr.strip().splitlines() or ["?"])[-1]
        return f"a-mano {nuevo[:7]}: lo que Cece le añade ya no encaja ({motivo[:200]})"
    parche.write_bytes(subprocess.run(["git", "-C", str(a.motor), "-c", "core.autocrlf=false", "diff", "HEAD", "--", "engine"], capture_output=True, check=True).stdout)
    git(a.motor, "reset", "-q", "--hard", nuevo)

    # --- el commit y la versión
    def cambia(ruta, de, por):
        f = a.repo / ruta
        s, n = re.subn(de, por, f.read_text(encoding="utf-8"), count=1)
        if n != 1:
            raise SystemExit(f"no encuentro {de} en {ruta}")
        f.write_text(s, encoding="utf-8", newline="\n")
    v = re.search(r'kVersion = "(\d+)\.(\d+)\.(\d+)"', (a.repo / "src/cece-local-ai-run.cpp").read_text(encoding="utf-8")).groups()
    version = f"{v[0]}.{v[1]}.{int(v[2]) + 1}"
    cambia("CMakeLists.txt", r"set\(CECE_FAST_COMMIT [0-9a-f]{40}\)", f"set(CECE_FAST_COMMIT {nuevo})")
    cambia("src/motor_fast.hpp", r'kFastVersion = "[^"]+"', f'kFastVersion = "{nuevo[:7]}-1"')
    cambia("src/cece-local-ai-run.cpp", r'kVersion = "[^"]+"', f'kVersion = "{version}"')
    cambia("README.md", r"badge/version-[\d.]+-", f"badge/version-{version}-")
    cambia("docs/CAMBIOS.md", r"\n## ", f"\n## 🏁 {version}: Cece Gigant Model Fast Motor, up to date\n\nThe engine it's based on has a new version (`{nuevo[:7]}`). This one brings it, with everything Cece adds on top, and it passes the same tests.\n\n## ")
    return f"listo {version}"


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")  # (con «-I» Python no mira PYTHONIOENCODING, y en Windows la consola no sabe escribir «→»)
    # (el motivo puede llevar un trozo de su código, y acaba en un aviso: sin nada que GitHub pueda tomar por otra cosa)
    print(re.sub(r"[`@<>\x00-\x1f]", " ", main()))
