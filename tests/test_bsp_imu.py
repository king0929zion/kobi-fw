#!/usr/bin/env python3
"""Compile the production BSP IMU block against a bounded fake I²C bus."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
src = (ROOT / 'components/esp32_c5_touch_lcd_2_8/bsp_board.c').read_text()
driver = src[src.index('static esp_err_t imu_clear('):src.index('esp_err_t bsp_environment_init(')]
stubs = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef int esp_err_t;
typedef int i2c_master_bus_handle_t;
typedef struct { int dev_handle, accel_lsb_div; } qmi8658_dev_t;
typedef struct {float accelX, accelY, accelZ, gyroX, gyroY, gyroZ, temperature;} qmi8658_data_t;
typedef struct {float x,y,z,gx,gy,gz,temp;} bsp_imu_data_t;
#define ESP_OK 0
#define ESP_ERR_INVALID_ARG -1
#define ESP_ERR_INVALID_STATE -2
#define ESP_ERR_TIMEOUT -3
#define ESP_ERR_NOT_FOUND -4
#define QMI8658_ADDRESS_HIGH 0x6b
#define QMI8658_ADDRESS_LOW 0x6a
#define QMI8658_ACCEL_ODR_500HZ 4
#define QMI8658_CTRL5 6
#define QMI8658_AX_L 0x35
#define ESP_RETURN_ON_ERROR(code, tag, message) do { int e=(code); if(e) return e; } while(0)
#define ESP_LOGI(...)
#define pdMS_TO_TICKS(n) (n)
#define pdTRUE 1
static qmi8658_dev_t imu;
static bool imu_ready, locked, mutex_busy;
static int sensor_mutex = 1, probes[2], init_count, reads, clears, configured;
static int probe_status[2] = {ESP_OK, ESP_ERR_NOT_FOUND};
static int who_status[2], read_status;
static int bsp_i2c_init(void) { return ESP_OK; }
static int init_locks(void) { return ESP_OK; }
static int bsp_i2c_get_handle(void) { return 1; }
static int idx(int addr) { assert(addr==QMI8658_ADDRESS_HIGH || addr==QMI8658_ADDRESS_LOW); return addr==QMI8658_ADDRESS_LOW; }
static bool xSemaphoreTake(int m, int ticks) { assert(m==1 && ticks<=65 && !locked); if(mutex_busy) return false; return locked=true; }
static void xSemaphoreGive(int m) { assert(m==1 && locked); locked=false; }
static int i2c_master_probe(int bus, int addr, int ms) { assert(locked&&bus==1&&ms==35); probes[idx(addr)]++; return probe_status[idx(addr)]; }
static int i2c_master_bus_rm_device(int handle) { assert(locked&&handle); clears++; return 0; }
static int qmi8658_init(qmi8658_dev_t *d, int bus, int addr) {
    assert(locked && bus==1 && d->dev_handle==0); init_count++;
    d->dev_handle=addr; d->accel_lsb_div=4096; return who_status[idx(addr)];
}
static int qmi8658_set_accel_odr(qmi8658_dev_t *d, int rate) {assert(locked&&d->dev_handle&&rate==4); return 0;}
static int qmi8658_write_register(qmi8658_dev_t *d, int reg, int value) {assert(locked&&d->dev_handle&&reg==6&&value==3); configured++; return 0;}
static void qmi8658_set_accel_unit_mps2(qmi8658_dev_t *d, bool yes){assert(d->dev_handle&&yes);}
static void qmi8658_set_gyro_unit_rads(qmi8658_dev_t *d, bool yes){assert(d->dev_handle&&!yes);}
static int qmi8658_read_sensor_data(qmi8658_dev_t *d, qmi8658_data_t *v) {
    (void)d; (void)v; return ESP_ERR_TIMEOUT; /* It fails its unrelated temperature transaction. */
}
static int i2c_master_transmit_receive(int h, uint8_t *reg, int tn, uint8_t *dst, int n, int ms) {
    assert(locked && h && *reg==QMI8658_AX_L && tn==1 && n==6 && ms==35); reads++;
    if(read_status) return read_status;
    const uint8_t raw[] = {0, 0xf0, 0, 8, 0, 0x10}; /* -4096,+2048,+4096 */
    memcpy(dst,raw,sizeof raw); return 0;
}
'''
scenario = r'''
int main(void) {
    assert(bsp_imu_init()==0 && probes[0]==1 && probes[1]==0 && configured==1);
    assert(bsp_imu_init()==0 && init_count==1);
    bsp_imu_data_t all;
    assert(bsp_imu_get_data(&all)==ESP_ERR_TIMEOUT);
    float x=8.f,y=8.f,z=8.f;
    assert(bsp_imu_get_accel(&x,&y,&z)==0 && reads==1 && x==-1.f&&y==.5f&&z==1.f);
    read_status=ESP_ERR_TIMEOUT;
    x=7.f;
    assert(bsp_imu_get_accel(&x,&y,&z)==ESP_ERR_TIMEOUT && x==7.f && reads==2);
    mutex_busy=true;
    assert(bsp_imu_get_accel(&x,&y,&z)==ESP_ERR_TIMEOUT && reads==2);
    mutex_busy=false;
    who_status[0]=ESP_ERR_NOT_FOUND;
    probe_status[1]=0;
    assert(bsp_imu_recover()==0 && imu.dev_handle==QMI8658_ADDRESS_LOW && configured==2 && clears==2);
    probe_status[0]=ESP_ERR_TIMEOUT;
    probe_status[1]=ESP_ERR_NOT_FOUND;
    assert(bsp_imu_recover()==ESP_ERR_TIMEOUT && !imu_ready);
    probe_status[0]=ESP_ERR_NOT_FOUND;
    assert(bsp_imu_recover()==ESP_ERR_NOT_FOUND && !imu_ready);
    assert(bsp_imu_get_accel(&x,&y,&z)==ESP_ERR_INVALID_STATE && reads==2);
    probe_status[1]=0; read_status=0;
    assert(bsp_imu_init()==0 && bsp_imu_get_accel(&x,&y,&z)==0 && reads==3);
    puts("Maze IMU BSP PASS: preferred/alternate ID, bounded burst, recoverable timeout vs missing");
}
'''
with tempfile.TemporaryDirectory(prefix='kobi-imu-bsp-') as work:
    path = Path(work) / 'imu_test.c'
    exe = Path(work) / 'imu_test'
    path.write_text(stubs + driver + scenario)
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c11','-Wall', '-Wextra', '-Werror',
                    '-fsanitize=undefined', path, '-o', exe], check=True)
    subprocess.run([exe], check=True)
