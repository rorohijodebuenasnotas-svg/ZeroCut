#!/usr/bin/env bash
set -e

cd "$(dirname "$0")"

# Corrige marcas de tiempo futuras cuando el archivo viene de un ZIP
touch Makefile *.c *.h *.html 2>/dev/null || true

# Detectar Android / Termux y elegir compilador automaticamente
MAKE_ARGS=()
if ! command -v gcc >/dev/null 2>&1 && command -v clang >/dev/null 2>&1; then
  MAKE_ARGS+=("CC=clang")
fi

# Recompila siempre desde cero para la arquitectura local y asegura permiso de ejecucion
make "${MAKE_ARGS[@]}" clean
make "${MAKE_ARGS[@]}"
chmod +x ./cineforja

if [ "$1" = "--test" ]; then
  ./cineforja --check-gpu
  ./cineforja --selftest
elif [ "$1" = "--check-gpu" ]; then
  ./cineforja --check-gpu
else
  PORT="${1:-8080}"
  ./cineforja --check-gpu
  echo "Abriendo ZeroCut nativo en http://127.0.0.1:${PORT}/"
  ./cineforja --serve "$PORT" editor.html
fi
