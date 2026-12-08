#include "char_states.h"

#include <stdint.h>

extern const uint8_t fubuki_wx_day_200x200_gif_start[] asm("_binary_fubuki_wx_day_200x200_gif_start");
extern const uint8_t fubuki_wx_night_200x200_gif_start[] asm("_binary_fubuki_wx_night_200x200_gif_start");
extern const uint8_t fubuki_wx_rain_200x200_gif_start[] asm("_binary_fubuki_wx_rain_200x200_gif_start");
extern const uint8_t fubuki_wx_cloud_200x200_gif_start[] asm("_binary_fubuki_wx_cloud_200x200_gif_start");
extern const uint8_t fubuki_wx_unk_200x200_gif_start[] asm("_binary_fubuki_wx_unk_200x200_gif_start");
extern const uint8_t gura_dehum_200x200_gif_start[] asm("_binary_gura_dehum_200x200_gif_start");
extern const uint8_t gura_relax_200x200_gif_start[] asm("_binary_gura_relax_200x200_gif_start");
extern const uint8_t gura_rest_200x200_gif_start[] asm("_binary_gura_rest_200x200_gif_start");

const lv_image_dsc_t fubuki_wx_day = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 190746,
    .data = fubuki_wx_day_200x200_gif_start,
};

const lv_image_dsc_t fubuki_wx_night = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 203770,
    .data = fubuki_wx_night_200x200_gif_start,
};

const lv_image_dsc_t fubuki_wx_rain = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 192305,
    .data = fubuki_wx_rain_200x200_gif_start,
};

const lv_image_dsc_t fubuki_wx_cloud = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 189060,
    .data = fubuki_wx_cloud_200x200_gif_start,
};

const lv_image_dsc_t fubuki_wx_unk = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 179320,
    .data = fubuki_wx_unk_200x200_gif_start,
};

const lv_image_dsc_t gura_dehum = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 147174,
    .data = gura_dehum_200x200_gif_start,
};

const lv_image_dsc_t gura_relax = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 191258,
    .data = gura_relax_200x200_gif_start,
};

const lv_image_dsc_t gura_rest = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RAW,
    .header.flags = 0,
    .header.w = CHAR_FRAME_W,
    .header.h = CHAR_FRAME_H,
    .header.stride = 0,
    .data_size = 176278,
    .data = gura_rest_200x200_gif_start,
};
