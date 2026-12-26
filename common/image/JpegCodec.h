#pragma once
// Narrow C ABI: buffers allocated by the codec must be freed by the codec.
#if defined(_WIN32)
#  if defined(RC_IMAGE_BUILD)
#    define RC_IMAGE_API __declspec(dllexport)
#  else
#    define RC_IMAGE_API __declspec(dllimport)
#  endif
#else
#  define RC_IMAGE_API
#endif
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*RcJpegWriteFn)(void*, void*, int);
RC_IMAGE_API int rc_jpeg_write(RcJpegWriteFn fn, void* context, int w, int h, int comp, const void* data, int quality);
RC_IMAGE_API int rc_jpeg_info(const unsigned char* data, int len, int* w, int* h, int* comp);
RC_IMAGE_API unsigned char* rc_jpeg_load(const unsigned char* data, int len, int* w, int* h, int* comp, int desired);
RC_IMAGE_API void rc_jpeg_free(void* pixels);
#ifdef __cplusplus
}
#endif
