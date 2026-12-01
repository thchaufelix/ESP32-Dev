#include "char_states.h"

#include <stdint.h>

extern const uint8_t fubuki_wx_day_244x240_gif_start[] asm("_binary_fubuki_wx_day_244x240_gif_start");
extern const uint8_t fubuki_wx_night_244x240_gif_start[] asm("_binary_fubuki_wx_night_244x240_gif_start");
extern const uint8_t fubuki_wx_rain_244x240_gif_start[] asm("_binary_fubuki_wx_rain_244x240_gif_start");
extern const uint8_t fubuki_wx_cloud_244x240_gif_start[] asm("_binary_fubuki_wx_cloud_244x240_gif_start");
extern const uint8_t fubuki_wx_unk_244x240_gif_start[] asm("_binary_fubuki_wx_unk_244x240_gif_start");
extern const uint8_t gura_dehum_244x240_gif_start[] asm("_binary_gura_dehum_244x240_gif_start");
extern const uint8_t gura_relax_244x240_gif_start[] asm("_binary_gura_relax_244x240_gif_start");
extern const uint8_t gura_rest_244x240_gif_start[] asm("_binary_gura_rest_244x240_gif_start");

const lv_image_dsc_t fubuki_wx_day = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 268593,
    .data = fubuki_wx_day_244x240_gif_start,
};

const lv_image_dsc_t fubuki_wx_night = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 282989,
    .data = fubuki_wx_night_244x240_gif_start,
};

const lv_image_dsc_t fubuki_wx_rain = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 264719,
    .data = fubuki_wx_rain_244x240_gif_start,
};

const lv_image_dsc_t fubuki_wx_cloud = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 262131,
    .data = fubuki_wx_cloud_244x240_gif_start,
};

const lv_image_dsc_t fubuki_wx_unk = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 244529,
    .data = fubuki_wx_unk_244x240_gif_start,
};

const lv_image_dsc_t gura_dehum = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 207470,
    .data = gura_dehum_244x240_gif_start,
};

const lv_image_dsc_t gura_relax = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 260208,
    .data = gura_relax_244x240_gif_start,
};

const lv_image_dsc_t gura_rest = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 245748,
    .data = gura_rest_244x240_gif_start,
};
