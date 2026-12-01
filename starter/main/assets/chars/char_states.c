#include "char_states.h"

#include <stdint.h>

extern const uint8_t fubuki_wx_day_266x240_bin_start[] asm("_binary_fubuki_wx_day_266x240_bin_start");
extern const uint8_t fubuki_wx_night_266x240_bin_start[] asm("_binary_fubuki_wx_night_266x240_bin_start");
extern const uint8_t fubuki_wx_rain_266x240_bin_start[] asm("_binary_fubuki_wx_rain_266x240_bin_start");
extern const uint8_t fubuki_wx_cloud_266x240_bin_start[] asm("_binary_fubuki_wx_cloud_266x240_bin_start");
extern const uint8_t fubuki_wx_unk_266x240_bin_start[] asm("_binary_fubuki_wx_unk_266x240_bin_start");
extern const uint8_t gura_dehum_266x240_bin_start[] asm("_binary_gura_dehum_266x240_bin_start");
extern const uint8_t gura_relax_266x240_bin_start[] asm("_binary_gura_relax_266x240_bin_start");
extern const uint8_t gura_rest_266x240_bin_start[] asm("_binary_gura_rest_266x240_bin_start");

#define FRAME_BYTES (CHAR_FRAME_W * CHAR_FRAME_H * 2)

const lv_image_dsc_t fubuki_wx_day = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RGB565,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = CHAR_FRAME_W * 2,
    .data_size = FRAME_BYTES,
    .data = fubuki_wx_day_266x240_bin_start,
};

const lv_image_dsc_t fubuki_wx_night = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RGB565,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = CHAR_FRAME_W * 2,
    .data_size = FRAME_BYTES,
    .data = fubuki_wx_night_266x240_bin_start,
};

const lv_image_dsc_t fubuki_wx_rain = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RGB565,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = CHAR_FRAME_W * 2,
    .data_size = FRAME_BYTES,
    .data = fubuki_wx_rain_266x240_bin_start,
};

const lv_image_dsc_t fubuki_wx_cloud = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RGB565,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = CHAR_FRAME_W * 2,
    .data_size = FRAME_BYTES,
    .data = fubuki_wx_cloud_266x240_bin_start,
};

const lv_image_dsc_t fubuki_wx_unk = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RGB565,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = CHAR_FRAME_W * 2,
    .data_size = FRAME_BYTES,
    .data = fubuki_wx_unk_266x240_bin_start,
};

const lv_image_dsc_t gura_dehum = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RGB565,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = CHAR_FRAME_W * 2,
    .data_size = FRAME_BYTES,
    .data = gura_dehum_266x240_bin_start,
};

const lv_image_dsc_t gura_relax = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RGB565,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = CHAR_FRAME_W * 2,
    .data_size = FRAME_BYTES,
    .data = gura_relax_266x240_bin_start,
};

const lv_image_dsc_t gura_rest = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RGB565,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = CHAR_FRAME_W * 2,
    .data_size = FRAME_BYTES,
    .data = gura_rest_266x240_bin_start,
};
