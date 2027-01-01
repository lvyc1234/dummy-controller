/* CDC ACM only. Keep the application VID/PID, serial, CDC interfaces and
 * endpoint addresses. The application-only vendor interface is omitted. */
#include "boot.h"
#include "rx.h"
#include "usbd_core.h"
#include "usbd_ctlreq.h"
#include "usbd_ioreq.h"
#include "main.h"
#include <string.h>

#define EP_IN  0x81u
#define EP_OUT 0x01u
#define EP_CMD 0x82u
#define PACKET 64u
#define ALIGNED __attribute__((aligned(4)))

extern PCD_HandleTypeDef hpcd_USB_OTG_FS;
static USBD_HandleTypeDef dev;
static rx_t queue;
static uint8_t ALIGNED rx[PACKET],tx[128];
static uint8_t ALIGNED coding[PACKET]={0x00,0xc2,0x01,0,0,0,8};
static volatile bool online,tx_pending,zlp;

static uint8_t ALIGNED device_desc[]={
    18,1,0,2,0xef,2,1,64,0x09,0x12,0x32,0x0d,0x00,0x04,1,2,3,1
};
static uint8_t ALIGNED cfg[]={
    9,2,75,0,2,1,0,0xc0,50,
    8,11,0,2,2,2,1,0,              /* IAD */
    9,4,0,0,1,2,2,1,0,
    5,0x24,0,0x10,0x01,            /* CDC 1.10 */
    5,0x24,1,0,1,                   /* Call management */
    4,0x24,2,2,                     /* ACM */
    5,0x24,6,0,1,                   /* Union */
    7,5,EP_CMD,3,8,0,16,
    9,4,1,0,2,0x0a,0,0,0,
    7,5,EP_OUT,2,PACKET,0,0,
    7,5,EP_IN,2,PACKET,0,0
};
_Static_assert(sizeof(cfg)==75 && sizeof(device_desc)==18,"CDC descriptors");

static uint8_t *config(uint16_t *n) { *n=sizeof cfg;return cfg; }
static uint8_t *device(USBD_SpeedTypeDef speed,uint16_t *n) {
    (void)speed;
    *n=sizeof device_desc;
    return device_desc;
}
static uint8_t *language(USBD_SpeedTypeDef speed,uint16_t *n) {
    static uint8_t ALIGNED lang[]={4,3,9,4};
    (void)speed;
    *n=sizeof lang;
    return lang;
}
static uint8_t *string(const char *s,uint16_t *n) {
    static uint8_t ALIGNED text[64];
    USBD_GetString((uint8_t *)s,text,n);
    return text;
}
static uint8_t *manufacturer(USBD_SpeedTypeDef speed,uint16_t *n) {
    (void)speed;
    return string("Dummy",n);
}
static uint8_t *product(USBD_SpeedTypeDef speed,uint16_t *n) {
    (void)speed;
    return string("Dummy REF Boot",n);
}
static uint8_t *serial(USBD_SpeedTypeDef speed,uint16_t *n) {
    (void)speed;
    const uint32_t *uid=(const uint32_t *)UID_BASE;
    uint64_t v=((uint64_t)(uid[0]+uid[2])<<16)|(uid[1]>>16);
    char s[13]={0};
    for (int i=11;i>=0;--i,v>>=4) s[i]="0123456789ABCDEF"[v&15u];
    return string(s,n);
}
static uint8_t *unknown(USBD_HandleTypeDef *d,uint8_t index,uint16_t *n) {
    (void)index;
    *n=0;
    USBD_CtlError(d,&d->request);
    return NULL;
}
static USBD_DescriptorsTypeDef descriptor={
    .GetDeviceDescriptor=device,.GetLangIDStrDescriptor=language,
    .GetManufacturerStrDescriptor=manufacturer,.GetProductStrDescriptor=product,
    .GetSerialStrDescriptor=serial,.GetConfigurationStrDescriptor=product,
    .GetInterfaceStrDescriptor=product
};

static uint8_t init(USBD_HandleTypeDef *d,uint8_t idx) {
    (void)idx;
    rx_reset(&queue,false);
    tx_pending=zlp=false;
    d->pClassData=&queue;
    if (USBD_LL_OpenEP(d,EP_IN,USBD_EP_TYPE_BULK,PACKET)!=USBD_OK ||
        USBD_LL_OpenEP(d,EP_OUT,USBD_EP_TYPE_BULK,PACKET)!=USBD_OK ||
        USBD_LL_OpenEP(d,EP_CMD,USBD_EP_TYPE_INTR,8)!=USBD_OK ||
        USBD_LL_PrepareReceive(d,EP_OUT,rx,PACKET)!=USBD_OK) return USBD_FAIL;
    online=true;
    return USBD_OK;
}
static uint8_t deinit(USBD_HandleTypeDef *d,uint8_t idx) {
    (void)idx;
    online=tx_pending=zlp=false;
    if (d->pClassData) {
        USBD_LL_CloseEP(d,EP_IN);
        USBD_LL_CloseEP(d,EP_OUT);
        USBD_LL_CloseEP(d,EP_CMD);
        d->pClassData=NULL;
    }
    rx_reset(&queue,false);
    return USBD_OK;
}
static uint8_t setup(USBD_HandleTypeDef *d,USBD_SetupReqTypedef *r) {
    static uint8_t ALIGNED zero[4];
    if (r->bmRequest==0x02 && !r->wLength && r->wValue==USB_FEATURE_EP_HALT &&
        (r->bRequest==USB_REQ_CLEAR_FEATURE || r->bRequest==USB_REQ_SET_FEATURE))
        return USBD_OK;
    if (r->wIndex==0) {
        if (r->bmRequest==0x21 && r->bRequest==0x20 && r->wLength==7)
            return USBD_CtlPrepareRx(d,coding,7);
        if (r->bmRequest==0xa1 && r->bRequest==0x21 && r->wLength==7)
            return USBD_CtlSendData(d,coding,7);
        if (r->bmRequest==0x21 && (r->bRequest==0x22 || r->bRequest==0x23) && !r->wLength)
            return USBD_OK;
    }
    if (r->wIndex<=1 && r->wValue==0) {
        if (r->bmRequest==0x81 && r->bRequest==USB_REQ_GET_INTERFACE && r->wLength==1)
            return USBD_CtlSendData(d,zero,1);
        if (r->bmRequest==0x01 && r->bRequest==USB_REQ_SET_INTERFACE && !r->wLength)
            return USBD_OK;
        if (r->bmRequest==0x81 && r->bRequest==USB_REQ_GET_STATUS && r->wLength==2)
            return USBD_CtlSendData(d,zero,2);
    }
    USBD_CtlError(d,r);
    return USBD_FAIL;
}
static uint8_t data_out(USBD_HandleTypeDef *d,uint8_t ep) {
    if (ep!=EP_OUT || !online) return USBD_FAIL;
    const uint32_t n=USBD_LL_GetRxDataSize(d,ep);
    if (n>PACKET) rx_reset(&queue,true);
    else for (uint32_t i=0;i<n;i++) rx_push(&queue,rx[i]);
    return USBD_LL_PrepareReceive(d,EP_OUT,rx,PACKET);
}
static uint8_t data_in(USBD_HandleTypeDef *d,uint8_t ep) {
    if (ep!=(EP_IN&0x7f)) return USBD_OK;
    if (zlp) {
        zlp=false;
        if (USBD_LL_Transmit(d,EP_IN,tx,0)==USBD_OK) return USBD_OK;
    }
    tx_pending=false;
    return USBD_OK;
}
static USBD_ClassTypeDef cdc={
    .Init=init,.DeInit=deinit,.Setup=setup,.DataIn=data_in,.DataOut=data_out,
    .GetFSConfigDescriptor=config,.GetUsrStrDescriptor=unknown
};

void OTG_FS_IRQHandler(void) { HAL_PCD_IRQHandler(&hpcd_USB_OTG_FS); }

void usb_start(void) {
    if (USBD_Init(&dev,&descriptor,DEVICE_FS)!=USBD_OK ||
        USBD_RegisterClass(&dev,&cdc)!=USBD_OK) Error_Handler();
    if (USBD_Start(&dev)!=USBD_OK) Error_Handler();
}

void usb_stop(void) {
    HAL_NVIC_DisableIRQ(OTG_FS_IRQn);
    USBD_DeInit(&dev);
}

int usb_next(void) { return rx_take(&queue); }

void usb_reply(const char *s) {
    const size_t n=strlen(s);
    const uint32_t t=clock_ms();
    if (!online || n>=sizeof tx) return;
    while (tx_pending) if (clock_ms()-t>100) return;
    HAL_NVIC_DisableIRQ(OTG_FS_IRQn);
    if (online && dev.dev_state==USBD_STATE_CONFIGURED) {
        memcpy(tx,s,n);
        tx[n]='\n';
        tx_pending=true;
        zlp=((n+1u)%PACKET)==0;
        if (USBD_LL_Transmit(&dev,EP_IN,tx,(uint16_t)(n+1))!=USBD_OK)
            tx_pending=zlp=false;
    }
    HAL_NVIC_EnableIRQ(OTG_FS_IRQn);
}
