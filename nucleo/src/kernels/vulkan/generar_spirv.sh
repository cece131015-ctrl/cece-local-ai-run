#!/bin/sh
# Vuelve a compilar los shaders a SPIR-V y los guarda en spirv.h (solo hace falta al cambiar matvec.comp).
# Necesita glslc (Vulkan SDK o el paquete glslc).  El resultado se guarda en el repositorio: para compilar el
# programa no hace falta el SDK de Vulkan.
set -e
cd "$(dirname "$0")"
salida=spirv.h
echo "// spirv.h - generado por generar_spirv.sh a partir de matvec.comp (no editar a mano)" > $salida
echo "#pragma once" >> $salida
echo "#include <cstdint>" >> $salida
echo "#include <cstddef>" >> $salida
for t in 0 1 2 3 6 7 8 10 11 12 13 14 20 23 30 39; do
    glslc -O --target-env=vulkan1.0 -DTIPO=$t matvec.comp -o /tmp/matvec_$t.spv
    spirv-val /tmp/matvec_$t.spv 2>/dev/null || true
    echo "static const uint32_t kMatvec$t[] = {" >> $salida
    od -An -v -tx4 /tmp/matvec_$t.spv | awk '{for(i=1;i<=NF;i++) printf "0x%s,", $i; print ""}' >> $salida
    echo "};" >> $salida
done
echo "struct ShaderMatvec { int tipo; const uint32_t * codigo; size_t bytes; };" >> $salida
echo "static const ShaderMatvec kShadersMatvec[] = {" >> $salida
for t in 0 1 2 3 6 7 8 10 11 12 13 14 20 23 30 39; do echo "    {$t, kMatvec$t, sizeof(kMatvec$t)}," >> $salida; done
echo "};" >> $salida
echo "listo: $salida"
