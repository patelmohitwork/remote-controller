#include "JpegCodec.h"
#include <vector>
#include <cstdint>
#include <iostream>
static void sink(void* ctx, void* data, int len) {
    auto& v=*static_cast<std::vector<unsigned char>*>(ctx); auto* p=static_cast<unsigned char*>(data); v.insert(v.end(),p,p+len);
}
int main(){
    std::vector<unsigned char> rgb(64*48*3,100), bytes;
    if(!rc_jpeg_write(sink,&bytes,64,48,3,rgb.data(),85) || bytes.empty()) return 1;
    int w=0,h=0,c=0;
    if(!rc_jpeg_info(bytes.data(),int(bytes.size()),&w,&h,&c) || w!=64 || h!=48) return 2;
    auto* output=rc_jpeg_load(bytes.data(),int(bytes.size()),&w,&h,&c,3);
    if(!output || w!=64 || h!=48) {rc_jpeg_free(output);return 3;}
    bool valid=output[0]>=95 && output[0]<=105;rc_jpeg_free(output);
    if(!valid || rc_jpeg_load(reinterpret_cast<const unsigned char*>("bad"),3,&w,&h,&c,3)) return 4;
    if(rc_jpeg_write(sink,&bytes,0,48,3,rgb.data(),85)) return 5;
    std::cout<<"JPEG module: encode, decode, validation and same-module release passed\n";return 0;
}
