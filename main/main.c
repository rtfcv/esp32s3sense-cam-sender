#define PWDN_GPIO_NUM     -1
#define RESET_GPIO_NUM    -1
#define XCLK_GPIO_NUM     10
#define SIOD_GPIO_NUM     40
#define SIOC_GPIO_NUM     39

#define Y9_GPIO_NUM       48
#define Y8_GPIO_NUM       11
#define Y7_GPIO_NUM       12
#define Y6_GPIO_NUM       14
#define Y5_GPIO_NUM       16
#define Y4_GPIO_NUM       18
#define Y3_GPIO_NUM       17
#define Y2_GPIO_NUM       15
#define VSYNC_GPIO_NUM    38
#define HREF_GPIO_NUM     47
#define PCLK_GPIO_NUM     13

#define LED_GPIO_NUM      21


#include <stdio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>

#include "esp_camera.h"
#include "esp_wifi.h"
#include "esp_now.h"
#include "esp_log.h"
#include <esp_netif.h>
#include <esp_event.h>
#include <esp_mac.h>
#include <nvs_flash.h>

#include "driver/usb_serial_jtag.h"

#define TAG "TX"
#define CHUNK 200   // ESP-NOW safe payload

// static uint8_t receiver_mac[6] = {0x00,0x00,0x00,0x00,0x00,0x00};
static uint8_t receiver_mac[6] = {0x58,0xe6,0xc5,0x13,0x92,0xbc};
QueueHandle_t frame_queue;

static void init_espnow()
{
    // Init WiFi
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // --- REQUIRED: Initialize networking stack ---
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    wifi_init_config_t wifi_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi_cfg));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_ERROR_CHECK(esp_now_init());

    esp_now_peer_info_t peer = {0};
    memcpy(peer.peer_addr, receiver_mac, 6);
    peer.channel = 0;
    peer.encrypt = false;
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));
}

static void init_camera()
{
    // Init camera (example config)
      camera_config_t camera_config = {
      .pin_pwdn = PWDN_GPIO_NUM,
      .pin_reset = RESET_GPIO_NUM,
      .pin_xclk = XCLK_GPIO_NUM,
      .pin_sccb_sda = SIOD_GPIO_NUM,
      .pin_sccb_scl = SIOC_GPIO_NUM,
      .pin_d7 = Y9_GPIO_NUM,
      .pin_d6 = Y8_GPIO_NUM,
      .pin_d5 = Y7_GPIO_NUM,
      .pin_d4 = Y6_GPIO_NUM,
      .pin_d3 = Y5_GPIO_NUM,
      .pin_d2 = Y4_GPIO_NUM,
      .pin_d1 = Y3_GPIO_NUM,
      .pin_d0 = Y2_GPIO_NUM,
      .pin_vsync = VSYNC_GPIO_NUM,
      .pin_href = HREF_GPIO_NUM,
      .pin_pclk = PCLK_GPIO_NUM,

      .xclk_freq_hz = 20000000,          // The clock frequency of the image sensor
      .fb_location = CAMERA_FB_IN_PSRAM, // Set the frame buffer storage location
      .pixel_format = PIXFORMAT_JPEG,    // The pixel format of the image: PIXFORMAT_ + YUV422|GRAYSCALE|RGB565|JPEG
      // .frame_size = FRAMESIZE_QVGA,      // The resolution size of the image: FRAMESIZE_ + QVGA|CIF|VGA|SVGA|XGA|SXGA|UXGA
      .frame_size = FRAMESIZE_QQVGA,      // The resolution size of the image: FRAMESIZE_ + QVGA|CIF|VGA|SVGA|XGA|SXGA|UXGA
      .jpeg_quality = 15,                // The quality of the JPEG image, ranging from 0 to 63.
      .fb_count = 2,                     // The number of frame buffers to use.
      .grab_mode = CAMERA_GRAB_LATEST    //  The image capture mode.
  };

    ESP_ERROR_CHECK(esp_camera_init(&camera_config));
}

static void init_serial(){
    // Init UART to PC
    // Configure USB SERIAL JTAG
    usb_serial_jtag_driver_config_t usb_serial_jtag_config = {
        .rx_buffer_size = 1*1024,
        .tx_buffer_size = 10*1024,
    };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb_serial_jtag_config));
    ESP_LOGI("usb_serial_jtag echo", "USB_SERIAL_JTAG init done");
}

static void send_frame_esp_serial_old(void *param)
{
    camera_fb_t *recv_fb = NULL;

    while(xQueueReceive(frame_queue, &recv_fb, portMAX_DELAY) == pdTRUE){
        if (recv_fb == NULL) continue;

        const char start[] = "JPEGSTART\n";
        usb_serial_jtag_write_bytes(start, strlen(start), portMAX_DELAY);

        size_t pos = 0;
        while (pos < recv_fb->len) {
            size_t chunk = 64;  // safe chunk size
            if (pos + chunk > recv_fb->len)
                chunk = recv_fb->len - pos;

            usb_serial_jtag_write_bytes(recv_fb->buf + pos, chunk, portMAX_DELAY);

            // allow USB driver to flush
            vTaskDelay(1);
            pos += chunk;
        }

        const char end[] = "JPEGEND\n";
        usb_serial_jtag_write_bytes(end, strlen(end), portMAX_DELAY);

        vTaskDelay(1);
        esp_camera_fb_return(recv_fb); recv_fb = NULL;
        vTaskDelay(1);
    }
}

static void send_frame_esp_serial(void *param)
{
    camera_fb_t *recv_fb = NULL;

    while (xQueueReceive(frame_queue, &recv_fb, portMAX_DELAY) == pdTRUE) {
        if (recv_fb == NULL) {
            continue;
        }

        uint32_t len = (uint32_t)recv_fb->len;

        // 4-byte magic + 4-byte length
        uint8_t header[8] = {
            'J', 'G', 'P', 'G',                 // magic
            (uint8_t)(len & 0xFF),
            (uint8_t)((len >> 8) & 0xFF),
            (uint8_t)((len >> 16) & 0xFF),
            (uint8_t)((len >> 24) & 0xFF),
        };

        usb_serial_jtag_write_bytes(header, sizeof(header), portMAX_DELAY);

        size_t pos = 0;
        while (pos < recv_fb->len) {
            size_t chunk = 64;
            if (pos + chunk > recv_fb->len) {
                chunk = recv_fb->len - pos;
            }

            usb_serial_jtag_write_bytes(recv_fb->buf + pos, chunk, portMAX_DELAY);
            pos += chunk;
            vTaskDelay(1);
        }

        esp_camera_fb_return(recv_fb);
        recv_fb = NULL;
        vTaskDelay(1);
    }
}



static void send_frame_esp(void *param)
{
    camera_fb_t *recv_fb = NULL;

    while(xQueueReceive(frame_queue, &recv_fb, portMAX_DELAY) == pdTRUE){
        if (recv_fb == NULL) continue;

        uint8_t *jpg = recv_fb->buf;
        size_t len = recv_fb->len;
        ESP_LOGI("send_frame","trying to send data (%u bytes)", (unsigned)len);
        size_t pos = 0;

        while (pos < len) {
            size_t chunk = (len - pos > CHUNK) ? CHUNK : (len - pos);
            esp_now_send(receiver_mac, jpg + pos, chunk);
            pos += chunk;
            vTaskDelay(1);
        }

        // return the frame AFTER sending
        esp_camera_fb_return(recv_fb);
        recv_fb = NULL;
        vTaskDelay(1);
    }
}

static void get_frame(void *param){
    camera_fb_t *fb;
    while (1) {
        fb = esp_camera_fb_get();
        ESP_LOGI("main_loop","trying to get FB");

        if (!fb) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }

        // queue the pointer (queue holds camera_fb_t*)
        if (xQueueSend(frame_queue, &fb, pdMS_TO_TICKS(10000)) != pdTRUE) {
            // queue full or failed: return the frame immediately
            esp_camera_fb_return(fb);
            fb = NULL;
            vTaskDelay(1);
            continue;
        }
        vTaskDelay(1);
        // DO NOT call esp_camera_fb_return(fb) here if send succeeded.
    }
}

void app_main(void)
{
    init_espnow();
    init_serial();
    init_camera();

    ESP_LOGI(TAG, "Sender ready");

    frame_queue = xQueueCreate(1, sizeof(camera_fb_t*));
    if (frame_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create frame queue");
        return;
    }

    esp_log_level_set("*", ESP_LOG_WARN);

    TaskHandle_t pxCreatedTask1;
    xTaskCreatePinnedToCore(get_frame, "get_frame", 12288, NULL, 4, &pxCreatedTask1, 1);

    TaskHandle_t pxCreatedTask2;
    // xTaskCreatePinnedToCore(send_frame_esp, "send_frame_esp", 12288, NULL, 4, &pxCreatedTask2, 0);
    xTaskCreatePinnedToCore(send_frame_esp_serial, "send_frame_serial", 12288, NULL, 4, &pxCreatedTask2, 0);
}
