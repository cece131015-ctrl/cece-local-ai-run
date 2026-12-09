#!/bin/sh
# sistema (sh): información del equipo (Linux y macOS)
cat > /dev/null
echo "Sistema: $(uname -srm)"
if [ -r /proc/cpuinfo ]; then cpu=$(sed -n 's/^model name[[:space:]]*: //p' /proc/cpuinfo | head -n 1)
else cpu=$(sysctl -n machdep.cpu.brand_string 2>/dev/null); fi
echo "CPU: ${cpu:-desconocida} ($(getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null) hilos)"
if [ -r /proc/meminfo ]; then
  awk '/^MemTotal/{t=$2} /^MemAvailable/{a=$2} END{printf "RAM: %.1f GB libres de %.1f GB\n", a/1048576, t/1048576}' /proc/meminfo
else
  t=$(sysctl -n hw.memsize 2>/dev/null || echo 0)
  awk -v t="$t" 'BEGIN{printf "RAM: %.1f GB en total\n", t/1073741824}'
fi
df -h "${CECE_DATOS:-$HOME}" 2>/dev/null | awk 'NR==2{print "Disco: " $4 " libres de " $2}'
