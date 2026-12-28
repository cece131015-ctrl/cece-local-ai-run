// cece_rs.h - la puerta entre el C++ de Cece y lo que ya está en Rust (rust/).  Entra un JSON ({"op": "…", …}) y sale otro
// ({"ok": true, …} o {"ok": false, "error": "…"}).  Lo que devuelve se suelta con cece_rs_soltar.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
char * cece_rs(const char * peticion);
void cece_rs_soltar(char * respuesta);
#ifdef __cplusplus
}
#endif
