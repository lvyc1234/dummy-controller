/*
* The ASCII protocol is a simpler, human readable alternative to the main native
* protocol.
* In the future this protocol might be extended to support selected GCode commands.
* For a list of supported commands see doc/ascii-protocol.md
*/

/* Includes ------------------------------------------------------------------*/

#include "common_inc.h"
#include "ascii_processor.hpp"

/* Private macros ------------------------------------------------------------*/
/* Private typedef -----------------------------------------------------------*/
/* Global constant data ------------------------------------------------------*/
/* Global variables ----------------------------------------------------------*/
/* Private constant data -----------------------------------------------------*/
#define MAX_LINE_LENGTH 256
#define TO_STR_INNER(s) #s
#define TO_STR(s) TO_STR_INNER(s)
/* Private variables ---------------------------------------------------------*/
/* Private function prototypes -----------------------------------------------*/
/* Function implementations --------------------------------------------------*/


// @brief Executes an ASCII protocol command
// @param buffer buffer of ASCII encoded characters
// @param len size of the buffer
void ASCII_protocol_process_line(const uint8_t* buffer, size_t len, StreamSink &response_channel, uint32_t epoch, bool expired)
{
    static_assert(sizeof(char) == sizeof(uint8_t));

    // copy everything into a local buffer so we can insert null-termination
    char cmd[MAX_LINE_LENGTH + 1];
    if (!len || len > MAX_LINE_LENGTH || memchr(buffer, 0, len)) return;
    memcpy(cmd, buffer, len);

    cmd[len] = 0; // null-terminate

    // Never turn a tardy fragment into an action. A late
    // disable still disables, but cannot arm or apply volatile settings.
    if (expired && cmd[0]!='?' && strcmp(cmd,"#GETJPOS") && strcmp(cmd,"#GETLPOS") &&
        strcmp(cmd,"!STOP") && strcmp(cmd,"!DISABLE")) {
        Respond(response_channel, cmd[0]=='J' ? "error J6 expired" : "error motion expired");
        return;
    }
    if (response_channel.channelType == StreamSink::CHANNEL_TYPE_USB)
        OnUsbAsciiCmd(cmd, len, response_channel, epoch, expired);
    else if (response_channel.channelType == StreamSink::CHANNEL_TYPE_UART4)
        OnUart4AsciiCmd(cmd, len, response_channel, epoch, expired);
    else if (response_channel.channelType == StreamSink::CHANNEL_TYPE_UART5)
        OnUart5AsciiCmd(cmd, len, response_channel);
}

static bool resetUsbLine;
// Called only by UsbServerTask before processing the first new packet.
void ASCII_reset_usb_line() { resetUsbLine = true; }

void ASCII_protocol_parse_stream(const uint8_t* buffer, size_t len, StreamSink &response_channel)
{
    // USB and UART can deliver fragments concurrently. Never finish a frame
    // using bytes from another control port.
    struct Line {
        uint8_t bytes[MAX_LINE_LENGTH];
        size_t used;
        bool discard;
        uint32_t epoch, started;
    };
    static Line usb{}, uart4{}, uart5{};
    if (response_channel.channelType == StreamSink::CHANNEL_TYPE_USB && resetUsbLine) {
        usb = {};
        resetUsbLine = false;
    }
    Line& line = response_channel.channelType == StreamSink::CHANNEL_TYPE_USB ? usb :
                 response_channel.channelType == StreamSink::CHANNEL_TYPE_UART4 ? uart4 : uart5;
    while (len--)
    {
        const uint8_t c = *buffer++;
        if (c == '\r' || c == '\n')
        {
            if (line.discard)
                Respond(response_channel, "error invalid line");
            else if (line.used)
            {
                ASCII_protocol_process_line(line.bytes,line.used,response_channel,line.epoch,
                                            uint32_t(HAL_GetTick()-line.started)>500u);
            }
            line.used = 0;
            line.discard = false;
        }
        else if (!line.discard)
        {
            if (!line.used)
            {
                line.epoch = AsciiMotionEpoch();
                line.started = HAL_GetTick();
            }
            if (!c || line.used == MAX_LINE_LENGTH)
                line.discard = true; // drain to EOL, never execute a prefix or suffix
            else
                line.bytes[line.used++] = c;
        }
    }
}
