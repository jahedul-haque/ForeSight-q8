#!/bin/sh
# Foresight Q8 QNX SDP 8.0 Master Stop Script
# Cleanly stops all 5 cockpit services + shared memory

STOP_DRIVERS=0
for arg in "$@"; do
    case "$arg" in
        --all|--drivers)
            STOP_DRIVERS=1
            ;;
        --help|-h)
            echo "Usage: stop_cluster.sh [--all|--drivers]"
            echo "  Stops cluster_ui, lidar_service, veh_resmgr, ai_copilot, mp3_service"
            echo "  --all / --drivers : also stop optional spi-bcm2711 and devc-serusb"
            exit 0
            ;;
    esac
done

SERVICES="cluster_ui lidar_service veh_resmgr ai_copilot mp3_service"

echo "=================================================================="
echo "  Stopping Foresight Q8 QNX 8.0 Services...                        "
echo "=================================================================="

# 1. Stop HAM first (if running) so it # 1. Send SIGTERM cleanly to all 5 cockpit services
echo "[1/3] Sending SIGTERM to cockpit services..."
for svc in $SERVICES; do
    if which slay > /dev/null 2>&1; then
        slay -Q -s TERM "$svc" > /dev/null 2>&1
    else
        killall "$svc" > /dev/null 2>&1
    fi
done

sleep 1

# 2. Force kill any remaining instances
echo "[2/3] Ensuring no stray service processes remain..."
for svc in $SERVICES; do
    if which slay > /dev/null 2>&1; then
        slay -Q -f -s KILL "$svc" > /dev/null 2>&1
    else
        killall -9 "$svc" > /dev/null 2>&1
    fi
done

if [ $STOP_DRIVERS -eq 1 ]; then
    echo "[*] Stopping optional SPI/USB serial drivers (spi-bcm2711, devc-serusb)..."
    for drv in spi-bcm2711 devc-serusb; do
        if which slay > /dev/null 2>&1; then
            slay -Q -s TERM "$drv" > /dev/null 2>&1
        else
            killall "$drv" > /dev/null 2>&1
        fi
    done
fi

# 3. Remove POSIX shared memory segments
echo "[3/3] Cleaning shared memory segments (/dev/shmem)..."
rm -f /dev/shmem/veh_shm /dev/shmem/mp3_shm /dev/shmem/lidar_shm

# 4. Verify nothing is left running
REMAINING=$(pidin ar 2>/dev/null | grep -E "cluster_ui|veh_resmgr|ai_copilot|mp3_service|lidar_service" | grep -v "grep")
if [ -n "$REMAINING" ]; then
    echo "[!] Some processes are still running (try running with root/su):"
    echo "$REMAINING"
    exit 1
fi

echo "[OK] All Foresight Q8 services stopped cleanly."
