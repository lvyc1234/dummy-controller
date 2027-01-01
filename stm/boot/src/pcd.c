/* REF loader-specific bridge between STM32 HAL PCD and Cube USB Device.
 * Keep a USB initialization error local so UART4 recovery can still work. */
#include <stdbool.h>
#include "usbd_core.h"
#include "usbd_ctlreq.h"
#include "usbd_ioreq.h"

PCD_HandleTypeDef hpcd_USB_OTG_FS;
static bool pcd_ok;

static bool endpoint(uint16_t address) {
    return address==0 || address==0x80 || address==1 || address==0x81 || address==0x82;
}

static USBD_StatusTypeDef status(HAL_StatusTypeDef rc) {
    return rc==HAL_OK?USBD_OK:rc==HAL_BUSY?USBD_BUSY:USBD_FAIL;
}

void HAL_PCD_MspInit(PCD_HandleTypeDef *p) {
    (void)p;
    GPIO_InitTypeDef pins={.Pin=GPIO_PIN_11|GPIO_PIN_12,.Mode=GPIO_MODE_AF_PP,
        .Pull=GPIO_NOPULL,.Speed=GPIO_SPEED_FREQ_VERY_HIGH,.Alternate=GPIO_AF10_OTG_FS};
    HAL_GPIO_Init(GPIOA,&pins);
    __HAL_RCC_USB_OTG_FS_CLK_ENABLE();
    HAL_NVIC_SetPriority(OTG_FS_IRQn,5,0);
}
void HAL_PCD_MspDeInit(PCD_HandleTypeDef *p) {
    (void)p;
    HAL_NVIC_DisableIRQ(OTG_FS_IRQn);
    __HAL_RCC_USB_OTG_FS_FORCE_RESET();
    __HAL_RCC_USB_OTG_FS_RELEASE_RESET();
    __HAL_RCC_USB_OTG_FS_CLK_DISABLE();
    HAL_GPIO_DeInit(GPIOA,GPIO_PIN_11|GPIO_PIN_12);
}
void HAL_PCD_SetupStageCallback(PCD_HandleTypeDef *p) {
    USBD_HandleTypeDef *d=p->pData;
    USBD_SetupReqTypedef *r=&d->request;
    USBD_ParseSetupRequest(r,(uint8_t *)p->Setup);
    const uint8_t recipient=r->bmRequest&0x1fu;
    const uint8_t type=r->bmRequest&USB_REQ_TYPE_MASK;
    if ((recipient==USB_REQ_RECIPIENT_ENDPOINT && !endpoint(r->wIndex)) ||
        (recipient==USB_REQ_RECIPIENT_INTERFACE && r->wIndex>1) ||
        recipient>USB_REQ_RECIPIENT_ENDPOINT ||
        (type!=USB_REQ_TYPE_STANDARD &&
         !(type==USB_REQ_TYPE_CLASS && recipient==USB_REQ_RECIPIENT_INTERFACE))) {
        USBD_CtlError(d,r);
        return;
    }
    USBD_LL_SetupStage(d,(uint8_t *)p->Setup);
}
void HAL_PCD_ResetCallback(PCD_HandleTypeDef *p) {
    USBD_LL_SetSpeed(p->pData,USBD_SPEED_FULL);
    USBD_LL_Reset(p->pData);
}
void HAL_PCD_DataOutStageCallback(PCD_HandleTypeDef *p,uint8_t ep) {
    if (ep<=1) USBD_LL_DataOutStage(p->pData,ep,p->OUT_ep[ep].xfer_buff);
}
void HAL_PCD_DataInStageCallback(PCD_HandleTypeDef *p,uint8_t ep) {
    if (ep<=2) USBD_LL_DataInStage(p->pData,ep,p->IN_ep[ep].xfer_buff);
}
void HAL_PCD_SuspendCallback(PCD_HandleTypeDef *p) { USBD_LL_Suspend(p->pData); }
void HAL_PCD_ResumeCallback(PCD_HandleTypeDef *p) { USBD_LL_Resume(p->pData); }
void HAL_PCD_DisconnectCallback(PCD_HandleTypeDef *p) { USBD_LL_DevDisconnected(p->pData); }

USBD_StatusTypeDef USBD_LL_Init(USBD_HandleTypeDef *d) {
    PCD_HandleTypeDef *p=&hpcd_USB_OTG_FS;
    p->Instance=USB_OTG_FS;
    p->pData=d;
    d->pData=p;
    p->Init.dev_endpoints=4;
    p->Init.speed=PCD_SPEED_FULL;
    p->Init.phy_itface=PCD_PHY_EMBEDDED;
    p->Init.ep0_mps=EP_MPS_64;
    p->Init.vbus_sensing_enable=DISABLE;
    if (HAL_PCD_Init(p)!=HAL_OK ||
        HAL_PCDEx_SetRxFiFo(p,128)!=HAL_OK ||
        HAL_PCDEx_SetTxFiFo(p,0,64)!=HAL_OK ||
        HAL_PCDEx_SetTxFiFo(p,1,64)!=HAL_OK ||
        HAL_PCDEx_SetTxFiFo(p,2,64)!=HAL_OK) {
        HAL_PCD_MspDeInit(p);
        return USBD_FAIL;
    }
    pcd_ok=true;
    return USBD_OK;
}
USBD_StatusTypeDef USBD_LL_DeInit(USBD_HandleTypeDef *d) {
    if (!pcd_ok) return USBD_OK;
    pcd_ok=false;
    if (HAL_PCD_DeInit(d->pData)==HAL_OK) return USBD_OK;
    HAL_PCD_MspDeInit(d->pData);
    return USBD_FAIL;
}
USBD_StatusTypeDef USBD_LL_Start(USBD_HandleTypeDef *d) {
    if (!pcd_ok || HAL_PCD_Start(d->pData)!=HAL_OK) return USBD_FAIL;
    HAL_NVIC_EnableIRQ(OTG_FS_IRQn);
    return USBD_OK;
}
USBD_StatusTypeDef USBD_LL_Stop(USBD_HandleTypeDef *d) {
    return pcd_ok?status(HAL_PCD_Stop(d->pData)):USBD_OK;
}
USBD_StatusTypeDef USBD_LL_OpenEP(USBD_HandleTypeDef *d,uint8_t e,uint8_t type,uint16_t n) {
    return endpoint(e)?status(HAL_PCD_EP_Open(d->pData,e,n,type)):USBD_FAIL;
}
USBD_StatusTypeDef USBD_LL_CloseEP(USBD_HandleTypeDef *d,uint8_t e) {
    return endpoint(e)?status(HAL_PCD_EP_Close(d->pData,e)):USBD_FAIL;
}
USBD_StatusTypeDef USBD_LL_FlushEP(USBD_HandleTypeDef *d,uint8_t e) {
    return endpoint(e)?status(HAL_PCD_EP_Flush(d->pData,e)):USBD_FAIL;
}
USBD_StatusTypeDef USBD_LL_StallEP(USBD_HandleTypeDef *d,uint8_t e) {
    return endpoint(e)?status(HAL_PCD_EP_SetStall(d->pData,e)):USBD_FAIL;
}
USBD_StatusTypeDef USBD_LL_ClearStallEP(USBD_HandleTypeDef *d,uint8_t e) {
    return endpoint(e)?status(HAL_PCD_EP_ClrStall(d->pData,e)):USBD_FAIL;
}
uint8_t USBD_LL_IsStallEP(USBD_HandleTypeDef *d,uint8_t e) {
    PCD_HandleTypeDef *p=d->pData;
    if (!endpoint(e)) return 1;
    return e&0x80?p->IN_ep[e&0x7fu].is_stall:p->OUT_ep[e].is_stall;
}
USBD_StatusTypeDef USBD_LL_SetUSBAddress(USBD_HandleTypeDef *d,uint8_t addr) {
    return status(HAL_PCD_SetAddress(d->pData,addr));
}
USBD_StatusTypeDef USBD_LL_Transmit(USBD_HandleTypeDef *d,uint8_t e,uint8_t *buf,uint16_t n) {
    return endpoint(e)?status(HAL_PCD_EP_Transmit(d->pData,e,buf,n)):USBD_FAIL;
}
USBD_StatusTypeDef USBD_LL_PrepareReceive(USBD_HandleTypeDef *d,uint8_t e,uint8_t *buf,uint16_t n) {
    return endpoint(e)?status(HAL_PCD_EP_Receive(d->pData,e,buf,n)):USBD_FAIL;
}
uint32_t USBD_LL_GetRxDataSize(USBD_HandleTypeDef *d,uint8_t e) {
    return endpoint(e)?HAL_PCD_EP_GetRxCount(d->pData,e):0;
}
void USBD_LL_Delay(uint32_t ms) { HAL_Delay(ms); }
