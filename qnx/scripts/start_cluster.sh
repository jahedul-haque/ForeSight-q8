#!/bin/sh
# Foresight Q8 launcher for QNX 8.0

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname "$0")" && pwd) || exit 1
BASE_DIR="${SCRIPT_DIR}/.."
SERIAL_DEV="${FORESIGHT_SERIAL_DEV:-/dev/serusb1}"
I2C_DEV="${FORESIGHT_I2C_DEV:-/dev/i2c1}"
MOCK_FLAG=""
LIDAR_MOCK_FLAG=""
CLUSTER_FLAGS="--no-spi"
BENCH_DEMO=""

UID_VAL=$(id -u 2>/dev/null)
if [ -n "$UID_VAL" ] && [ "$UID_VAL" -ne 0 ] 2>/dev/null; then
    echo "[!] Note: Running as non-root ($(id -un 2>/dev/null)). /dev/* resource nodes and GPIO require root ('su')."
fi

EXPECT_FPS_VAL=0
for arg in "$@"; do
    if [ "$EXPECT_FPS_VAL" -eq 1 ]; then
        CLUSTER_FLAGS="$CLUSTER_FLAGS --fps $arg"
        EXPECT_FPS_VAL=0
        continue
    fi
    case "$arg" in
        --mock)
            MOCK_FLAG="--mock"
            LIDAR_MOCK_FLAG="--mock"
            ;;
        --lidar-mock)
            LIDAR_MOCK_FLAG="--mock"
            ;;
        --voltage-demo | --coolant-demo | --ev-demo)
            if [ -n "$BENCH_DEMO" ] && [ "$BENCH_DEMO" != "$arg" ]; then
                echo "[!] Choose one bench demo per launch." >&2
                exit 2
            fi
            BENCH_DEMO="$arg"
            MOCK_FLAG="--mock"
            LIDAR_MOCK_FLAG="--mock"
            ;;
        --fps)
            EXPECT_FPS_VAL=1
            ;;
        --fps=*)
            CLUSTER_FLAGS="$CLUSTER_FLAGS --fps ${arg#--fps=}"
            ;;
        --spi)
            CLUSTER_FLAGS="$CLUSTER_FLAGS --spi"
            ;;
        --spi-only)
            CLUSTER_FLAGS="$CLUSTER_FLAGS --spi-only"
            ;;
        --spi-rot)
            CLUSTER_FLAGS="$CLUSTER_FLAGS --spi-rot"
            ;;
        --no-spi)
            CLUSTER_FLAGS="$CLUSTER_FLAGS --no-spi"
            ;;
    esac
done

# Locate binaries (check build/ first, then bin/)
if [ -f "${BASE_DIR}/build/veh_resmgr/veh_resmgr" ]; then
    LIDAR_BIN="${BASE_DIR}/build/lidar_service/lidar_service"
    RESMGR_BIN="${BASE_DIR}/build/veh_resmgr/veh_resmgr"
    CLUSTER_BIN="${BASE_DIR}/build/cluster_ui/cluster_ui"
    MP3_BIN="${BASE_DIR}/build/mp3_service/mp3_service"
    COPILOT_BIN="${BASE_DIR}/build/ai_copilot/ai_copilot"
elif [ -f "${BASE_DIR}/bin/veh_resmgr" ]; then
    LIDAR_BIN="${BASE_DIR}/bin/lidar_service"
    RESMGR_BIN="${BASE_DIR}/bin/veh_resmgr"
    CLUSTER_BIN="${BASE_DIR}/bin/cluster_ui"
    MP3_BIN="${BASE_DIR}/bin/mp3_service"
    COPILOT_BIN="${BASE_DIR}/bin/ai_copilot"
else
    echo "[!] Error: Binaries not found. Follow the README build and deployment instructions."
    exit 1
fi

for binary in "$RESMGR_BIN" "$LIDAR_BIN" "$CLUSTER_BIN" "$COPILOT_BIN" "$MP3_BIN"; do
    if [ ! -x "$binary" ]; then
        echo "[!] Missing or non-executable binary: $binary" >&2
        exit 1
    fi
done

# Clean stale shared memory segments and old instances
killall cluster_ui ai_copilot mp3_service veh_resmgr lidar_service 2>/dev/null
rm -f /dev/shmem/veh_shm /dev/shmem/mp3_shm /dev/shmem/lidar_shm

# Start USB serial driver first (unless --mock forced), then auto-detect /dev/serusb*
if [ "$MOCK_FLAG" != "--mock" ] && [ -z "$FORESIGHT_SERIAL_DEV" ]; then
    FOUND_SER=$(ls /dev/serusb* 2>/dev/null | head -n 1)
    if [ -z "$FOUND_SER" ]; then
        echo "[+] Launching USB CDC-ACM Serial driver for ECU..."
        devc-serusb -F -b 115200 &
        for _w in 1 2 3; do
            sleep 1
            FOUND_SER=$(ls /dev/serusb* 2>/dev/null | head -n 1)
            [ -n "$FOUND_SER" ] && break
        done
    fi
    if [ -n "$FOUND_SER" ]; then
        SERIAL_DEV="$FOUND_SER"
        echo "[+] Detected ECU USB serial port: $SERIAL_DEV"
    fi
fi
if [ -n "$MOCK_FLAG" ]; then
    echo "[*] --mock enabled: Launching ECU telemetry in Bench SIM mode..."
elif [ ! -e "$SERIAL_DEV" ]; then
    echo "[*] ECU serial device '$SERIAL_DEV' not attached yet. Flagging ECU as NOT CONNECTED until real data arrives."
fi

# Start the BSP driver for the default I2C bus if needed
if [ "$I2C_DEV" = /dev/i2c1 ] && [ ! -e "$I2C_DEV" ] && [ "$LIDAR_MOCK_FLAG" != "--mock" ]; then
    if which i2c-bcm2711 > /dev/null 2>&1; then
        echo "[+] Starting i2c-bcm2711 for Distance Sensor (/dev/i2c1)..."
        i2c-bcm2711 -p0xfe804000 -i149 --b100000 --u1 &
        sleep 1
    else
        echo "[!] Warning: /dev/i2c1 missing and i2c-bcm2711 not found in PATH."
    fi
fi

# Start SPI driver if Adafruit 2.8" ILI9341 requested (--spi or --spi-only)
case " $CLUSTER_FLAGS " in
*" --spi "*|*" --spi-only "*)
    if [ ! -e /dev/io-spi/spi0/dev0 ]; then
        if which spi-bcm2711 > /dev/null 2>&1; then
            echo "[+] Starting spi-bcm2711 for Adafruit 2.8\" ILI9341..."
            spi-bcm2711 -c "${SCRIPT_DIR}/spi_ili9341.conf" &
            sleep 1
        else
            echo "[!] Warning: spi-bcm2711 not found in PATH."
        fi
    fi
    ;;
esac

echo "[*] Foresight Q8: QNX 8.0 fixed-priority scheduling"
(
    case "$BENCH_DEMO" in
        --voltage-demo) export FORESIGHT_MOCK_VOLTAGE_TREND=1 ;;
        --coolant-demo) export FORESIGHT_MOCK_COOLANT_RISE=1 ;;
        --ev-demo) export FORESIGHT_MOCK_EV_WARNING=1 ;;
    esac
    exec on -p 50f "$RESMGR_BIN" $MOCK_FLAG --device "$SERIAL_DEV"
) &
sleep 1
on -p 55f "$LIDAR_BIN" $LIDAR_MOCK_FLAG --i2c "$I2C_DEV" --threshold 500 &
on -p 40f "$CLUSTER_BIN" $CLUSTER_FLAGS &
sleep 1
MODEL_DIR="$BASE_DIR/build/models"
MODEL_PATH="${FORESIGHT_MODEL_PATH:-}"
if [ -z "$MODEL_PATH" ]; then
    DEFAULT_MODEL="$MODEL_DIR/qwen2.5-0.5b-instruct-q4_k_m.gguf"
    if [ -f "$DEFAULT_MODEL" ]; then
        MODEL_PATH="$DEFAULT_MODEL"
    else
        set -- "$MODEL_DIR"/*.gguf
        if [ "$#" -eq 1 ] && [ -f "$1" ]; then
            MODEL_PATH="$1"
        elif [ "$#" -gt 1 ]; then
            echo "[!] Multiple GGUF files found. Set FORESIGHT_MODEL_PATH to select one." >&2
        fi
    fi
fi
(
    LOCAL_LLAMA_DIR="$BASE_DIR/../llama-runtime"
    if [ -r "$LOCAL_LLAMA_DIR/libllama.so.0" ]; then
        export LD_LIBRARY_PATH="$LOCAL_LLAMA_DIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    fi
    if [ -n "$MODEL_PATH" ]; then
        exec on -p 9r "$COPILOT_BIN" --model "$MODEL_PATH"
    fi
    exec on -p 9r "$COPILOT_BIN"
) &
SDL_AUDIO_DEVICE_SAMPLE_FRAMES="${SDL_AUDIO_DEVICE_SAMPLE_FRAMES:-6912}" \
    on -p 8r "$MP3_BIN" --dir "$BASE_DIR/../music" &
echo "[*] Services launched. Check pidin and the cockpit service panel for status."
