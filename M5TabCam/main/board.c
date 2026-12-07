#include "board.h"

#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "bsp/m5stack_tab5.h"
#include "driver/gpio.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch_st7123.h"
#include "esp_timer.h"
#include "esp_video_device.h"
#include "esp_video_ioctl.h"
#include "linux/videodev2.h"

enum { CAMERA_BUFFERS = 2 };

static int camera_fd;
static const uint16_t *buffers[CAMERA_BUFFERS];
static struct v4l2_buffer frame;
static size_t frame_bytes;

static uint32_t panel_bitrate(void)
{
    ESP_ERROR_CHECK(bsp_i2c_init());
    esp_err_t result = ESP_FAIL;
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        result = bsp_feature_enable(BSP_FEATURE_TOUCH, true);
        if (result == ESP_OK) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    ESP_ERROR_CHECK(result);
    vTaskDelay(pdMS_TO_TICKS(500));

    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        if (i2c_master_probe(bsp_i2c_get_handle(), ESP_LCD_TOUCH_IO_I2C_ST7123_ADDRESS, 100) == ESP_OK) {
            const esp_lcd_panel_io_i2c_config_t config = ESP_LCD_TOUCH_IO_I2C_ST7123_CONFIG();
            esp_lcd_panel_io_handle_t io;
            uint8_t version;
            ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(bsp_i2c_get_handle(), &config, &io));
            result = esp_lcd_panel_io_rx_param(io, 0, &version, sizeof(version));
            ESP_ERROR_CHECK(esp_lcd_panel_io_del(io));
            ESP_ERROR_CHECK(result);
            return version == 1 ? 965 : BSP_LCD_MIPI_DSI_LANE_BITRATE_MBPS;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return BSP_LCD_MIPI_DSI_LANE_BITRATE_MBPS;
}

void display_start_white(void)
{
    const bsp_display_config_t config = {
        .dsi_bus.lane_bit_rate_mbps = panel_bitrate(),
    };
    bsp_lcd_handles_t lcd = {0};
    ESP_ERROR_CHECK(bsp_display_new_with_handles(&config, &lcd));

    // The BSP's backlight is active high. Drive the two extremes directly.
    ESP_ERROR_CHECK(bsp_display_brightness_deinit());
    ESP_ERROR_CHECK(gpio_reset_pin(BSP_LCD_BACKLIGHT));
    ESP_ERROR_CHECK(gpio_set_level(BSP_LCD_BACKLIGHT, 0));
    ESP_ERROR_CHECK(gpio_set_direction(BSP_LCD_BACKLIGHT, GPIO_MODE_OUTPUT));

    // Draw once into the existing DPI framebuffer. Keep scanning it for the entire test.
    void *white;
    ESP_ERROR_CHECK(esp_lcd_dpi_panel_get_frame_buffer(lcd.panel, 1, &white));
    memset(white, 0xff, BSP_LCD_H_RES * BSP_LCD_V_RES * sizeof(uint16_t));
    ESP_ERROR_CHECK(esp_cache_msync(white, BSP_LCD_H_RES * BSP_LCD_V_RES * sizeof(uint16_t),
                                   ESP_CACHE_MSYNC_FLAG_DIR_C2M));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(lcd.panel, true));
}

void display_light(bool on)
{
    gpio_set_level(BSP_LCD_BACKLIGHT, on);
}

void camera_start(image_layout_t *image)
{
    const bsp_camera_cfg_t camera_config = {0};
    ESP_ERROR_CHECK(bsp_camera_start(&camera_config));
    camera_fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDWR);
    ESP_ERROR_CHECK(camera_fd >= 0 ? ESP_OK : ESP_FAIL);

    struct v4l2_format format = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
    ESP_ERROR_CHECK(ioctl(camera_fd, VIDIOC_G_FMT, &format) == 0 ? ESP_OK : ESP_FAIL);
    if (format.fmt.pix.pixelformat != V4L2_PIX_FMT_RGB565) {
        // esp_video 2.0 can return an unset type in the initial G_FMT reply.
        format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        format.fmt.pix.pixelformat = V4L2_PIX_FMT_RGB565;
        ESP_ERROR_CHECK(ioctl(camera_fd, VIDIOC_S_FMT, &format) == 0 ? ESP_OK : ESP_FAIL);
    }
    const struct v4l2_pix_format *pix = &format.fmt.pix;
    unsigned row_bytes = pix->bytesperline ? pix->bytesperline : pix->width * sizeof(uint16_t);
    ESP_ERROR_CHECK(pix->pixelformat == V4L2_PIX_FMT_RGB565 &&
                    pix->width >= SAMPLE_STEP && pix->width <= MAX_IMAGE_WIDTH &&
                    pix->height >= SAMPLE_STEP && pix->height <= MAX_IMAGE_HEIGHT &&
                    row_bytes >= pix->width * sizeof(uint16_t) && row_bytes % sizeof(uint16_t) == 0
                    ? ESP_OK : ESP_ERR_NOT_SUPPORTED);
    *image = (image_layout_t){pix->width, pix->height, row_bytes / sizeof(uint16_t)};
    frame_bytes = (image->height - 1) * row_bytes + image->width * sizeof(uint16_t);

    struct v4l2_requestbuffers request = {
        .count = CAMERA_BUFFERS,
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };
    ESP_ERROR_CHECK(ioctl(camera_fd, VIDIOC_REQBUFS, &request) == 0 &&
                    request.count == CAMERA_BUFFERS ? ESP_OK : ESP_FAIL);

    for (unsigned i = 0; i < CAMERA_BUFFERS; ++i) {
        struct v4l2_buffer buffer = {.index = i, .type = request.type, .memory = request.memory};
        ESP_ERROR_CHECK(ioctl(camera_fd, VIDIOC_QUERYBUF, &buffer) == 0 &&
                        buffer.length >= frame_bytes ? ESP_OK : ESP_FAIL);
        void *mapping = mmap(NULL, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, camera_fd, buffer.m.offset);
        ESP_ERROR_CHECK(mapping != MAP_FAILED && mapping != NULL ? ESP_OK : ESP_FAIL);
        buffers[i] = mapping;
        ESP_ERROR_CHECK(ioctl(camera_fd, VIDIOC_QBUF, &buffer) == 0 ? ESP_OK : ESP_FAIL);
    }

    const struct timeval timeout = {.tv_sec = 1};
    ESP_ERROR_CHECK(ioctl(camera_fd, VIDIOC_S_DQBUF_TIMEOUT, &timeout) == 0 ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(ioctl(camera_fd, VIDIOC_STREAMON, &request.type) == 0 ? ESP_OK : ESP_FAIL);
}

bool camera_next(const uint16_t **pixels, int64_t *ready_us)
{
    frame = (struct v4l2_buffer){.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
    if (ioctl(camera_fd, VIDIOC_DQBUF, &frame) != 0) {
        return false;
    }
    *ready_us = esp_timer_get_time();
    if (frame.index >= CAMERA_BUFFERS || (frame.flags & V4L2_BUF_FLAG_ERROR) || frame.bytesused < frame_bytes) {
        camera_release();
        return false;
    }
    *pixels = buffers[frame.index];
    return true;
}

void camera_release(void)
{
    ESP_ERROR_CHECK(ioctl(camera_fd, VIDIOC_QBUF, &frame) == 0 ? ESP_OK : ESP_FAIL);
}

void camera_set_gain(unsigned gain_index)
{
    struct v4l2_ext_control gain = {.id = V4L2_CID_GAIN, .value = gain_index};
    struct v4l2_ext_controls controls = {.count = 1, .controls = &gain};
    ESP_ERROR_CHECK_WITHOUT_ABORT(ioctl(camera_fd, VIDIOC_S_EXT_CTRLS, &controls) == 0
                                 ? ESP_OK : ESP_FAIL);
}
