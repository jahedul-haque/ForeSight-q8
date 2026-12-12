#!/bin/sh
set -eu

if [ "$#" -eq 0 ] || [ -z "$*" ]; then
    printf 'Usage: sh %s "your question" | --interactive\n' "$0" >&2
    exit 2
fi

QNX_DIR=$(CDPATH= cd "$(dirname "$0")/.." && pwd) || exit 1
COPILOT="$QNX_DIR/build/ai_copilot/ai_copilot"
MODEL="${FORESIGHT_MODEL_PATH:-$QNX_DIR/build/models/qwen2.5-0.5b-instruct-q4_k_m.gguf}"
if [ -z "${FORESIGHT_MODEL_PATH:-}" ] && [ ! -r "$MODEL" ]; then
    for candidate in "$QNX_DIR"/build/models/*.gguf; do
        [ -f "$candidate" ] || continue
        if [ -r "$MODEL" ]; then
            printf 'Multiple GGUF files found. Select one with FORESIGHT_MODEL_PATH.\n' >&2
            exit 1
        fi
        MODEL=$candidate
    done
fi

if [ ! -x "$COPILOT" ]; then
    printf 'Build the GGUF-enabled ai_copilot first. Expected executable: %s\n' "$COPILOT" >&2
    exit 1
fi
if [ ! -f "$MODEL" ] || [ ! -r "$MODEL" ]; then
    printf 'Cannot read GGUF: %s\nSet FORESIGHT_MODEL_PATH if your model has a different filename.\n' "$MODEL" >&2
    exit 1
fi

LLAMA_RUNTIME="$QNX_DIR/../llama-runtime"
if [ -r "$LLAMA_RUNTIME/libllama.so.0" ]; then
    export LD_LIBRARY_PATH="$LLAMA_RUNTIME${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi

if [ "$#" -eq 1 ] && [ "$1" = "--interactive" ]; then
    exec "$COPILOT" --model "$MODEL" --interactive
fi
exec "$COPILOT" --model "$MODEL" --ask "$*"
