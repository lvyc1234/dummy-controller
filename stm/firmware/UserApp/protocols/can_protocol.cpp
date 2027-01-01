#include "common_inc.h"
#include <cmath>


extern DummyRobot dummy;

void OnCanMessage(CAN_context* canCtx, CAN_RxHeaderTypeDef* rxHeader, uint8_t* data)
{
    // Common CAN message callback, uses ID 32~0x7FF.
    if (canCtx->handle->Instance == CAN1)
    {
        uint8_t id = rxHeader->StdId >> 7; // 4Bits ID & 7Bits Msg
        uint8_t cmd = rxHeader->StdId & 0x7F; // 4Bits ID & 7Bits Msg

        /*----------------------- ↓ Add Your CAN1 Packet Protocol Here ↓ ------------------------*/
        if (id < 1 || id > 6 || rxHeader->IDE != CAN_ID_STD || rxHeader->RTR != CAN_RTR_DATA)
            return;
        switch (cmd)
        {
            case 0x21: {
                if(rxHeader->DLC<5 || rxHeader->DLC>8 || data[4]>1) {
                    dummy.RefInvalidCurrent(id);
                    return;
                }
                float amps;
                memcpy(&amps,data,4);
                dummy.RefCurrent(id,amps);
                break;
            }
            case 0x23:
            {
                if (rxHeader->DLC < 5 || data[4] > 1) return;
                float position;
                memcpy(&position, data, sizeof(position));
                if (!std::isfinite(position) || fabsf(position) > 1000.f) return;
                dummy.motorJ[id]->UpdateAngleCallback(position, data[4] != 0);
                dummy.UpdateJointAnglesCallback(id);
                break;
            }
            case 0x24: {
                // Legacy inquiry returns a signed home offset in counts.
                // It is not a position sample and cannot acknowledge a move.
                if(id!=6) return;
                int32_t count=0;
                if(rxHeader->DLC==8) memcpy(&count,data,4);
                dummy.RefWristOffset(count,rxHeader->DLC==8);
                break;
            }
            case 0x25:
                 if (rxHeader->DLC < 4) return;
                 memcpy(&dummy.motorJ[id]->temperature, data, sizeof(uint32_t));//(uint32_t) (data);
                break;
            default:
                break;
        }
    } else if (canCtx->handle->Instance == CAN2)
    {
        /*----------------------- ↓ Add Your CAN2 Packet Protocol Here ↓ ------------------------*/
    }
    /*----------------------- ↑ Add Your Packet Protocol Here ↑ ------------------------*/
}
