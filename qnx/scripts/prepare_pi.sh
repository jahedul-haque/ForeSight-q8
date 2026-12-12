#!/bin/sh
# Set up and build this copy using the assets from a working installation.
set -eu

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    printf 'Usage: sh %s /path/to/working/cockpit [model.gguf]\n' "$0" >&2
    exit 2
fi

PROJECT_DIR=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd -P)
PREVIOUS_DIR=$(CDPATH= cd -- "$1" && pwd -P)
if [ "$PROJECT_DIR" = "$PREVIOUS_DIR" ]; then
    printf 'Use a separate checkout as the destination.\n' >&2
    exit 1
fi
BUILD_DIR="$PROJECT_DIR/qnx/build"
if [ -L "$BUILD_DIR" ]; then
    printf 'Use a real build directory in the new checkout: %s\n' "$BUILD_DIR" >&2
    exit 1
fi

copy_asset_dir() {
    asset=$1
    if [ -d "$PREVIOUS_DIR/$asset" ]; then
        printf 'Copying %s\n' "$asset"
        if [ -L "$PROJECT_DIR/$asset" ]; then
            rm "$PROJECT_DIR/$asset"
        fi
        mkdir -p "$PROJECT_DIR/$asset"
        if [ -n "$(find "$PROJECT_DIR/$asset" -type l -print)" ]; then
            printf 'Remove nested symlinks from the new copy before import: %s\n' "$asset" >&2
            exit 1
        fi
        cp -RL "$PREVIOUS_DIR/$asset/." "$PROJECT_DIR/$asset/"
    fi
}

MODEL_DIR="$PREVIOUS_DIR/qnx/build/models"
DEFAULT_MODEL=qwen2.5-0.5b-instruct-q4_k_m.gguf
MODEL_PATH=${2:-"$MODEL_DIR/$DEFAULT_MODEL"}
if [ "$#" -eq 1 ] && [ ! -f "$MODEL_PATH" ]; then
    set -- "$MODEL_DIR"/*.gguf
    if [ "$#" -ne 1 ] || [ ! -f "$1" ]; then
        printf 'Supply the path to your GGUF as the second argument. Checked %s\n' "$MODEL_DIR" >&2
        exit 1
    fi
    MODEL_PATH=$1
fi
if [ ! -r "$MODEL_PATH" ] || [ ! -f "$MODEL_PATH" ]; then
    printf 'Cannot read GGUF: %s\n' "$MODEL_PATH" >&2
    exit 1
fi
case "$MODEL_PATH" in
    *.gguf) ;;
    *) printf 'The model file must have a .gguf extension: %s\n' "$MODEL_PATH" >&2; exit 1 ;;
esac

copy_asset_dir sdk-include
copy_asset_dir llama-runtime

NEW_MODEL_DIR="$BUILD_DIR/models"
if [ -L "$NEW_MODEL_DIR" ]; then
    rm "$NEW_MODEL_DIR"
fi
mkdir -p "$NEW_MODEL_DIR"
NEW_MODEL_PATH="$NEW_MODEL_DIR/$(basename "$MODEL_PATH")"
for other_model in "$NEW_MODEL_DIR"/*.gguf; do
    if [ -f "$other_model" ] && [ "$other_model" != "$NEW_MODEL_PATH" ]; then
        printf 'This checkout already has another GGUF: %s\n' "$other_model" >&2
        exit 1
    fi
done
if [ -L "$NEW_MODEL_PATH" ]; then
    rm "$NEW_MODEL_PATH"
fi
if [ ! -f "$NEW_MODEL_PATH" ] || ! cmp -s "$MODEL_PATH" "$NEW_MODEL_PATH"; then
    printf 'Copying GGUF to %s\n' "$NEW_MODEL_PATH"
    if [ -L "$NEW_MODEL_PATH.tmp" ]; then
        rm "$NEW_MODEL_PATH.tmp"
    fi
    cp -L "$MODEL_PATH" "$NEW_MODEL_PATH.tmp"
    mv "$NEW_MODEL_PATH.tmp" "$NEW_MODEL_PATH"
fi

set -- -S "$PROJECT_DIR/qnx" -B "$BUILD_DIR" -G Ninja \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_SUPPRESS_REGENERATION=ON \
    -DFORESIGHT_ENABLE_GGUF=ON

SDK_INCLUDE="$PROJECT_DIR/sdk-include"
if [ -d "$SDK_INCLUDE" ]; then
    set -- "$@" "-DCMAKE_C_FLAGS=-I\"$SDK_INCLUDE\""
    LLAMA_HEADER="$SDK_INCLUDE/llama-b9006/llama.h"
    if [ ! -r "$LLAMA_HEADER" ]; then
        LLAMA_HEADER=$(find "$SDK_INCLUDE" -name llama.h -type f -print | head -n 1)
    fi
    if [ -n "$LLAMA_HEADER" ]; then
        set -- "$@" "-DFORESIGHT_LLAMA_INCLUDE_DIR=$(dirname "$LLAMA_HEADER")"
    fi
fi
if [ -d "$PROJECT_DIR/llama-runtime" ]; then
    set -- "$@" "-DCMAKE_LIBRARY_PATH=$PROJECT_DIR/llama-runtime"
fi
if [ -r /usr/include/SDL2/SDL.h ] && [ -r /usr/lib/libSDL2.so ]; then
    set -- "$@" -DSDL2_INCLUDE_DIR=/usr/include -DSDL2_LIB=/usr/lib/libSDL2.so
fi

cmake "$@"
cmake --build "$BUILD_DIR" --parallel 4
