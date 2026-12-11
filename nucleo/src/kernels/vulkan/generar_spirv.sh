#!/bin/sh
# Vuelve a compilar los shaders (matvec.comp y matmul.comp, con descuantizar.glsl) a SPIR-V y los guarda en spirv.h (solo hace falta al cambiar matvec.comp).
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
    for sh in matvec matmul; do
        glslc -O --target-env=vulkan1.0 -DTIPO=$t $sh.comp -o /tmp/${sh}_$t.spv
        spirv-val /tmp/${sh}_$t.spv 2>/dev/null || true
        nombre=$( [ $sh = matvec ] && echo kMatvec$t || echo kMatmul$t )
        echo "static const uint32_t $nombre[] = {" >> $salida
        od -An -v -tx4 /tmp/${sh}_$t.spv | awk '{for(i=1;i<=NF;i++) printf "0x%s,", $i; print ""}' >> $salida
        echo "};" >> $salida
    done
done
echo "struct ShaderMatvec { int tipo; const uint32_t * codigo; size_t bytes; const uint32_t * gemm; size_t bytes_gemm; };" >> $salida
echo "static const ShaderMatvec kShadersMatvec[] = {" >> $salida
for t in 0 1 2 3 6 7 8 10 11 12 13 14 20 23 30 39; do echo "    {$t, kMatvec$t, sizeof(kMatvec$t), kMatmul$t, sizeof(kMatmul$t)}," >> $salida; done
echo "};" >> $salida
# La activación de los expertos (silu.comp) va aparte, en spirv_silu.h.
glslc -O --target-env=vulkan1.0 silu.comp -o /tmp/silu.spv
{ echo "// spirv_silu.h - generado por generar_spirv.sh a partir de silu.comp (no editar a mano)"; echo "#pragma once"
  echo "#include <cstdint>"; echo "static const uint32_t kSilu[] = {"
  od -An -v -tx4 /tmp/silu.spv | awk '{for(i=1;i<=NF;i++) printf "0x%s,", $i; print ""}'; echo "};"; } > spirv_silu.h
echo "listo: $salida y spirv_silu.h"
