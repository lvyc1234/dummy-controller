#ifndef __ASCII_PROTOCOL_H
#define __ASCII_PROTOCOL_H


/* Includes ------------------------------------------------------------------*/
#include <fibre/protocol.hpp>

#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>

/* Exported types ------------------------------------------------------------*/
/* Exported constants --------------------------------------------------------*/
/* Exported variables --------------------------------------------------------*/
/* Exported macro ------------------------------------------------------------*/
/* Exported functions --------------------------------------------------------*/

/* Exported functions --------------------------------------------------------*/
void ASCII_protocol_parse_stream(const uint8_t* buffer, size_t len, StreamSink& response_channel);
void ASCII_reset_usb_line();
uint32_t AsciiMotionEpoch();
void OnUsbAsciiCmd(const char* _cmd, size_t _len, StreamSink& _responseChannel, uint32_t epoch, bool expired);
void OnUart4AsciiCmd(const char* _cmd, size_t _len, StreamSink& _responseChannel, uint32_t epoch, bool expired);
void OnUart5AsciiCmd(const char* _cmd, size_t _len, StreamSink& _responseChannel);

// Function to send messages back through specific channel (UART or USB-VCP).
// Use this function instead of printf because printf will send messages over ALL CHANNEL.
template<typename ... TArgs>
void Respond(StreamSink &output , const char *fmt, TArgs &&... args)
{
    // One write per response prevents a queue reply from splitting a line
    // between its payload and CRLF on USB CDC or the UART DMA channel.
    char response[224];
    const int len = snprintf(response, sizeof(response), fmt, std::forward<TArgs>(args)...);
    if (len < 0 || static_cast<size_t>(len) > sizeof(response) - 2)
    {
        static const uint8_t error[] = "error response length\r\n";
        output.process_bytes(error, sizeof(error) - 1, nullptr);
        return;
    }
    response[len] = '\r';
    response[len + 1] = '\n';
    output.process_bytes(reinterpret_cast<const uint8_t*>(response), len + 2, nullptr);
}


#endif /* __ASCII_PROTOCOL_H */
