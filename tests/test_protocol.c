#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <telemetry_protocol.h>
#include <crc16.h>
#include <qnx_shm_layout.h>
#include <lidar_protocol.h>
#include <mp3_protocol.h>

static void test_packet_size(void) {
    printf("[TEST] Checking telemetry_packet_t size and alignment...\n");
    printf("  sizeof(telemetry_packet_t) = %zu bytes\n", sizeof(telemetry_packet_t));
    assert(sizeof(telemetry_packet_t) == 48);
    printf("  [PASS] Struct size is strictly 48 bytes\n");
}

static void test_crc16(void) {
    printf("[TEST] Testing CRC16-CCITT calculation and corruption detection...\n");
    telemetry_packet_t pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.magic = PROTOCOL_MAGIC;
    pkt.version = PROTOCOL_VERSION;
    pkt.sequence = 42;
    pkt.rpm = 3500;
    pkt.speed_kph = 120;
    pkt.coolant_temp_c = 90;
    pkt.battery_mv = 13800;

    uint16_t computed = crc16_ccitt((const uint8_t *)&pkt, TELEMETRY_CRC_PAYLOAD_SIZE);
    pkt.crc16 = computed;

    uint16_t check = crc16_ccitt((const uint8_t *)&pkt, TELEMETRY_CRC_PAYLOAD_SIZE);
    assert(check == computed);
    printf("  CRC16 computed: 0x%04X\n", computed);

    pkt.rpm = 3501;
    uint16_t corrupted_check = crc16_ccitt((const uint8_t *)&pkt, TELEMETRY_CRC_PAYLOAD_SIZE);
    assert(corrupted_check != pkt.crc16);
    printf("  [PASS] Single bit corruption successfully detected\n");
}

static void test_seqlock(void) {
    printf("[TEST] Testing shared memory seqlock atomic read/write...\n");
    veh_shm_data_t shm;
    memset(&shm, 0, sizeof(shm));

    telemetry_packet_t test_pkt;
    memset(&test_pkt, 0, sizeof(test_pkt));
    test_pkt.magic = PROTOCOL_MAGIC;
    test_pkt.sequence = 101;
    test_pkt.rpm = 4200;
    test_pkt.speed_kph = 85;

    shm.seqlock++;
    shm.telemetry = test_pkt;
    shm.seqlock++;

    telemetry_packet_t read_back;
    bool ok = veh_shm_read_telemetry(&shm, &read_back);
    assert(ok);
    assert(read_back.sequence == 101);
    assert(read_back.rpm == 4200);
    assert(read_back.speed_kph == 85);
    printf("  [PASS] /veh_shm Seqlock consistent read verified\n");
}

static void test_lidar_threshold_contract(void) {
    printf("[TEST] Testing VL53L5CX LiDAR message-only-on-close contract...\n");
    assert(LIDAR_MSG_TYPE_TOO_CLOSE > 0x1FF); /* Must exceed QNX _IO_MAX */
    assert(MP3_MSG_TYPE_CMD > 0x1FF);

    uint16_t safe_dist = 950;
    uint16_t close_dist = 320;
    assert(!(safe_dist <= LIDAR_DEFAULT_THRESHOLD_MM));
    assert(close_dist <= LIDAR_DEFAULT_THRESHOLD_MM);
    printf("  [PASS] LiDAR IPC type 0x%04X > _IO_MAX and threshold filtering verified\n",
           LIDAR_MSG_TYPE_TOO_CLOSE);
}

static void test_mp3_seqlock(void) {
    printf("[TEST] Testing isolated /mp3_shm seqlock read/write...\n");
    mp3_shm_data_t shm;
    memset(&shm, 0, sizeof(shm));

    shm.seqlock++;
    shm.state = MP3_STATE_PLAYING;
    shm.volume_pct = 80;
    strcpy(shm.track_name, "test_track.mp3");
    shm.seqlock++;

    mp3_shm_data_t dst;
    bool ok = mp3_shm_read(&shm, &dst);
    assert(ok);
    assert(dst.state == MP3_STATE_PLAYING);
    assert(dst.volume_pct == 80);
    assert(strcmp(dst.track_name, "test_track.mp3") == 0);
    printf("  [PASS] /mp3_shm Seqlock consistent read verified\n");
}

int main(void) {
    printf("===========================================\n");
    printf("  Running Foresight Q8 Unit Tests          \n");
    printf("===========================================\n");
    test_packet_size();
    test_crc16();
    test_seqlock();
    test_lidar_threshold_contract();
    test_mp3_seqlock();
    printf("===========================================\n");
    printf("  ALL UNIT TESTS PASSED SUCCESSFULLY!     \n");
    printf("===========================================\n");
    return 0;
}
