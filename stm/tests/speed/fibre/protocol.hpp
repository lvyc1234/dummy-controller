#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
struct StreamSink {
    enum Kind { CHANNEL_TYPE_USB, CHANNEL_TYPE_UART4, CHANNEL_TYPE_UART5 } channelType;
    std::string text;
    int process_bytes(const uint8_t* src, size_t count, size_t*) {
        text.append(reinterpret_cast<const char*>(src), count);
        return 0;
    }
};
template<class... A> int make_protocol_function(A&&...) {return 0;}
template<class... A> int make_protocol_ro_property(A&&...) {return 0;}
template<class... A> int make_protocol_member_list(A&&...) {return 0;}
template<class... A> int make_protocol_object(A&&...) {return 0;}
