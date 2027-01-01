#pragma once
#include <cstdint>
constexpr unsigned CAN_ID_STD = 0, CAN_RTR_DATA = 0, DISABLE = 0, CAN1 = 1, CAN2 = 2;
struct CAN_HandleTypeDef { unsigned Instance; };
struct CAN_TxHeaderTypeDef { uint32_t StdId, ExtId, IDE, RTR, DLC, TransmitGlobalTime; };
using CAN_RxHeaderTypeDef = CAN_TxHeaderTypeDef;
struct CAN_context { CAN_HandleTypeDef* handle; };
void OnCanMessage(CAN_context*, CAN_RxHeaderTypeDef*, uint8_t*);
CAN_context* get_can_ctx(CAN_HandleTypeDef*);
bool CanSendMessage(CAN_context*, uint8_t*, CAN_TxHeaderTypeDef*);
uint32_t CanDceTxCount(uint32_t);
bool CanDceWaitTx(uint32_t,uint32_t);
void CanWaitCurrent(const volatile uint32_t&, uint32_t);
