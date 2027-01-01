#include "common_inc.h"
#include "ascii_processor.hpp"
#include "usbd_cdc.h"
#include "usbd_cdc_if.h"
#include "usb_device.h"
#include "interface_usb.hpp"

osThreadId_t usbServerTaskHandle;
USBStats_t usb_stats_ = {0};
static volatile uint32_t usbGeneration;

class USBSender : public PacketSink
{
public:
    USBSender(uint8_t endpoint_pair, const osSemaphoreId &sem_usb_tx)
        : endpoint_pair_(endpoint_pair), sem_usb_tx_(sem_usb_tx)
    {}

    int process_packet(const uint8_t *buffer, size_t length) override
    {
        // cannot send partial packets
        if (length > USB_TX_DATA_SIZE)
            return -1;
        const uint32_t generation = usbGeneration;
        if (hUsbDeviceFS.dev_state != USBD_STATE_CONFIGURED) return -1;
        if (osSemaphoreAcquire(sem_usb_tx_, PROTOCOL_SERVER_TIMEOUT_MS) != osOK)
        {
            usb_stats_.tx_overrun_cnt++;
            return -1;
        }

        taskENTER_CRITICAL();
        uint8_t status = generation == usbGeneration ?
            CDC_Transmit_FS(const_cast<uint8_t *>(buffer), length, endpoint_pair_) : USBD_FAIL;
        taskEXIT_CRITICAL();
        if (status != USBD_OK)
        {
            osSemaphoreRelease(sem_usb_tx_);
            return -1;
        }
        usb_stats_.tx_cnt++;

        return 0;
    }

private:
    uint8_t endpoint_pair_;
    const osSemaphoreId &sem_usb_tx_;
};

// Note we could have independent semaphores here to allow concurrent transmission
USBSender usb_packet_output_cdc(CDC_OUT_EP, sem_usb_tx);
USBSender usb_packet_output_native(ODRIVE_OUT_EP, sem_usb_tx);

class TreatPacketSinkAsStreamSink : public StreamSink
{
public:
    TreatPacketSinkAsStreamSink(PacketSink &output) : output_(output)
    {
        channelType = CHANNEL_TYPE_USB;
    }

    int process_bytes(const uint8_t *buffer, size_t length, size_t *processed_bytes)
    {
        // Loop to ensure all bytes get sent
        while (length)
        {
            size_t chunk = length < USB_TX_DATA_SIZE ? length : USB_TX_DATA_SIZE;
            if (output_.process_packet(buffer, chunk) != 0)
                return -1;
            buffer += chunk;
            length -= chunk;
            if (processed_bytes)
                *processed_bytes += chunk;
        }
        return 0;
    }

    size_t get_free_space()
    { return SIZE_MAX; }



private:
    PacketSink &output_;
} usb_stream_output(usb_packet_output_cdc);

// This is used by the printf feature. Hence the above statics, and below seemingly random ptr (it's externed)
// TODO: less spaghetti code
StreamSink *usbStreamOutputPtr = &usb_stream_output;

BidirectionalPacketBasedChannel usb_channel(usb_packet_output_native);


struct USBInterface
{
    uint8_t *rx_buf = nullptr;
    uint32_t rx_len = 0;
    volatile bool data_pending = false;
    uint8_t out_ep;
    uint8_t in_ep;
    USBSender &usb_sender;
};

// Note: statics make this less modular.
// Note: we use a single rx semaphore and loop over data_pending to allow a single pump loop thread
static USBInterface CDC_interface = {
    .rx_buf = nullptr,
    .rx_len = 0,
    .data_pending = false,
    .out_ep = CDC_OUT_EP,
    .in_ep = CDC_IN_EP,
    .usb_sender = usb_packet_output_cdc,
};
static USBInterface ODrive_interface = {
    .rx_buf = nullptr,
    .rx_len = 0,
    .data_pending = false,
    .out_ep = ODRIVE_OUT_EP,
    .in_ep = ODRIVE_IN_EP,
    .usb_sender = usb_packet_output_native,
};

void usb_reset_session(void)
{
    ++usbGeneration;
    CDC_interface.data_pending = ODrive_interface.data_pending = false;
    // A disconnect aborts an IN transfer without its completion callback.
    if (sem_usb_tx) osSemaphoreRelease(sem_usb_tx);
}

static void dispatch(USBInterface &port)
{
    uint8_t packet[USB_RX_DATA_SIZE];
    taskENTER_CRITICAL();
    if (!port.data_pending) { taskEXIT_CRITICAL(); return; }
    const uint32_t gen = usbGeneration;
    const uint32_t len = port.rx_len;
    port.data_pending = false;
    if (len <= sizeof packet) memcpy(packet, port.rx_buf, len);
    taskEXIT_CRITICAL();
    if (len && len <= sizeof packet && gen == usbGeneration) {
        if (port.out_ep == CDC_OUT_EP) {
            static uint32_t last;
            if (last != gen) { ASCII_reset_usb_line(); last = gen; }
            ASCII_protocol_parse_stream(packet, len, usb_stream_output);
        }
#ifndef REF_IO_BENCH
        else usb_channel.process_packet(packet, len);
#endif
    }
    taskENTER_CRITICAL();
    if (gen == usbGeneration) USBD_CDC_ReceivePacket(&hUsbDeviceFS, port.out_ep);
    taskEXIT_CRITICAL();
}

volatile uint32_t refUsbAlive;
static void UsbServerTask(void *ctx)
{
    (void) ctx;

    for (;;)
    {
        // const uint32_t usb_check_timeout = 1; // ms
        refUsbAlive=HAL_GetTick();
        osStatus sem_stat = osSemaphoreAcquire(sem_usb_rx, 100);
        if (sem_stat == osOK)
        {
            usb_stats_.rx_cnt++;

            dispatch(CDC_interface);
            dispatch(ODrive_interface);
        }
    }
}

// Called from CDC_Receive_FS callback function, this allows the communication
// thread to handle the incoming data
void usb_rx_process_packet(uint8_t *buf, uint32_t len, uint8_t endpoint_pair)
{
    USBInterface *usb_iface;
    if (endpoint_pair == CDC_interface.out_ep)
    {
        usb_iface = &CDC_interface;
    } else if (endpoint_pair == ODrive_interface.out_ep)
    {
        usb_iface = &ODrive_interface;
    } else
    {
        return;
    }

    // We don't allow the next USB packet until the previous one has been processed completely.
    // Therefore it's safe to write to these vars directly since we know previous processing is complete.
    usb_iface->rx_buf = buf;
    usb_iface->rx_len = len;
    usb_iface->data_pending = true;
    osSemaphoreRelease(sem_usb_rx);
}


const osThreadAttr_t usbServerTask_attributes = {
    .name = "UsbServerTask",
#ifdef REF_IO_BENCH
    .stack_size = 4096,
#else
    .stack_size = 6144,
#endif
    .priority = (osPriority_t) osPriorityNormal,
};

void StartUsbServer()
{
    // Start USB communication thread
    usbServerTaskHandle = osThreadNew(UsbServerTask, nullptr, &usbServerTask_attributes);
}
