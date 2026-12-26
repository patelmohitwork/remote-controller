#include "JpegCodec.h"
#define STB_IMAGE_STATIC
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

extern "C" {
int rc_jpeg_write(RcJpegWriteFn fn, void* context, int w, int h, int comp, const void* data, int quality) {
    if (!fn || !data || w <= 0 || h <= 0 || w > 8192 || h > 8192 || comp < 1 || comp > 4 || quality < 1 || quality > 100) return 0;
    return stbi_write_jpg_to_func(fn, context, w, h, comp, data, quality);
}
int rc_jpeg_info(const unsigned char* data, int len, int* w, int* h, int* comp) {
    if (!data || len <= 0 || !w || !h || !comp) return 0;
    return stbi_info_from_memory(data, len, w, h, comp);
}
unsigned char* rc_jpeg_load(const unsigned char* data, int len, int* w, int* h, int* comp, int desired) {
    int x=0,y=0,c=0;
    if (!w || !h || !comp || desired < 0 || desired > 4 || !rc_jpeg_info(data,len,&x,&y,&c) || x <= 0 || y <= 0 || x > 8192 || y > 8192) return nullptr;
    return stbi_load_from_memory(data, len, w, h, comp, desired);
}
void rc_jpeg_free(void* pixels) { stbi_image_free(pixels); }
}
