#include <iostream>
int rc_general_crypto_check();
int rc_cng_wire_check();
int rc_session_pairing_check();
int rc_socket_idle_check();
int main(){
    std::cout<<"Remote Expert Lite: local Windows CNG verification\n";
    if(int result=rc_general_crypto_check())return result;
    if(int result=rc_cng_wire_check())return result;
    if(int result=rc_session_pairing_check())return result;
    if(int result=rc_socket_idle_check())return result;
    std::cout<<"All local crypto, pairing and loopback checks passed.\n";return 0;
}
