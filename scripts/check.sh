#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

T0="$(date +%s)"

echo "=== [1/4] Building C++20 simulator binaries ==="
make -C sim_cpp all

echo "=== [2/4] Running baseline C++ test suites ==="
make -C sim_cpp test
./sim_cpp/build/shabbat_gremlin_az --test
./sim_cpp/build/shabbat_gremlin4_az --test
./sim_cpp/build/shabbat_gremlin4_az --verify-ts-parity sim/tests/gremlin_ts_parity_golden.json

echo "=== [2b] Running cross-stack C++ <-> TypeScript parity runner (Node 22 native) ==="
node tests/ts_parity_runner.mjs

echo "=== [3/4] Running Ring 1 Layer 1 (C++ config, determinism, telemetry, fuzzing, text-play) ==="
python3 -m unittest discover -s tests -p "test_layer1_*.py" -v

# Extension hooks for future Ring 1 layers:
if compgen -G "tests/test_scorecard_*.py" > /dev/null; then
  echo "=== [3b] Running Ring 1 Layer 2 (synthetic scorecard tests) ==="
  python3 -m unittest discover -s tests -p "test_scorecard_*.py" -v
fi
if compgen -G "tests/test_infra_*.py" > /dev/null; then
  echo "=== [3c] Running Ring 1 Infra tests (support gate & diff checklist) ==="
  python3 -m unittest discover -s tests -p "test_infra_*.py" -v
fi
if compgen -G "tests/test_layer3_*.py" > /dev/null; then
  echo "=== [3d] Running Ring 1 Layer 3 (warm-start & neural net mechanical invariants) ==="
  python3 -m unittest discover -s tests -p "test_layer3_*.py" -v
fi
if compgen -G "tests/test_layer4_*.py" > /dev/null; then
  echo "=== [3e] Running Ring 1 Layer 4 (Tier 1 optimizer & rule loop mock stress tests) ==="
  python3 -m unittest discover -s tests -p "test_layer4_*.py" -v
fi

echo "=== [4/4] Done ==="
T1="$(date +%s)"
echo "Elapsed: $((T1 - T0))s"
