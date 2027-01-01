#!/usr/bin/env bash
# WSL Ubuntu: 用 Python 3.9 重建 hb venv（prompt_toolkit 1.0.14 不兼容 Python 3.10+）
set -u
export PATH="$HOME/.local/bin:$PATH"
cd /home/snow/oh_build || exit 1
uv python install 3.9 2>&1 | tail -2
rm -rf hbvenv
uv venv --python 3.9 --seed hbvenv 2>&1 | tail -1
PY=/home/snow/oh_build/hbvenv/bin/python
uv pip install --python "$PY" /home/snow/oh_build/openharmony-v4.0-release/build/hb 2>&1 | tail -4
hbvenv/bin/python --version
cd /home/snow/oh_build/openharmony-v4.0-release || exit 1
echo "=== hb set --product-name nlef407 ==="
timeout 60 /home/snow/oh_build/hbvenv/bin/hb set --product-name nlef407 2>&1 | tail -12
echo "=== ohos_config.json after set ==="
cat ohos_config.json