#include <cstring>
#include <cmath>
#include "ctrl_step.hpp"
#include "communication.hpp"


CtrlStepMotor::CtrlStepMotor(CAN_HandleTypeDef* _hcan, uint8_t _id, bool _inverse,
                             uint8_t _reduction, float _angleLimitMin, float _angleLimitMax) :
    nodeID(_id), angleLimitMax(_angleLimitMax), angleLimitMin(_angleLimitMin),
    inverseDirection(_inverse), reduction(_reduction), hcan(_hcan)
{
    txHeader =
        {
            .StdId = 0,
            .ExtId = 0,
            .IDE = CAN_ID_STD,
            .RTR = CAN_RTR_DATA,
            .DLC = 8,
            .TransmitGlobalTime = DISABLE
        };
}


void CtrlStepMotor::SetEnable(bool _enable)
{
    TryEnable(_enable);
}

bool CtrlStepMotor::TryEnable(bool _enable)
{
    state = _enable ? FINISH : STOP;

    uint8_t mode = 0x01;
    txHeader.StdId = nodeID << 7 | mode;

    // Int to Bytes
    uint32_t val = _enable ? 1 : 0;
    auto* b = (unsigned char*) &val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);

    return CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}

void CtrlStepMotor::SetEnableTemp(bool _enable)
{
    uint8_t mode = 0x7d;
    txHeader.StdId = nodeID << 7 | mode;

    // Int to Bytes
    uint32_t val = _enable ? 1 : 0;
    auto* b = (unsigned char*) &val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}

void CtrlStepMotor::DoCalibration()
{
    uint8_t mode = 0x02;
    txHeader.StdId = nodeID << 7 | mode;

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::SetCurrentSetPoint(float _val)
{
    state = RUNNING;

    uint8_t mode = 0x03;
    txHeader.StdId = nodeID << 7 | mode;

    // Float to Bytes
    auto* b = (unsigned char*) &_val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::SetVelocitySetPoint(float _val)
{
    if (!std::isfinite(_val)) return;
    // Fibre raw motor units are not joint-space commands. In particular
    // a change of gears must not grant higher raw J6 speeds.
    const float limit = nodeID == 6 ? .05f : MotorRateLimit();
    if (!(limit > 0.f)) return;
    _val = fminf(limit, fmaxf(-limit, _val));
    state = RUNNING;
    uint8_t mode = 0x04;
    txHeader.StdId = nodeID << 7 | mode;

    // Float to Bytes
    auto* b = (unsigned char*) &_val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::SetPositionSetPoint(float _val)
{
    if (!std::isfinite(_val)) return;
    if(nodeID==6){ if(std::isfinite(_val) && fabsf(_val)<=.5f) SendPosition(_val,.05f); return; }
    uint8_t mode = 0x05;
    txHeader.StdId = nodeID << 7 | mode;

    // Float to Bytes
    auto* b = (unsigned char*) &_val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);
    canBuf[4] = 1; // Need ACK

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::SetPositionWithVelocityLimit(float _pos, float _vel)
{
    if (!nodeID || !std::isfinite(_pos) || !std::isfinite(_vel) || _vel<=0) return;
    if (nodeID==6 && fabsf(_pos)>.5f) return;
    SendPosition(_pos, nodeID==6 ? fminf(_vel,.05f) : _vel);
}

float CtrlStepMotor::JointRateLimit() const
{
    if (!nodeID || nodeID > 6 || reduction < 1 || reduction > 100) return 0.f;
    return fminf(nodeID == 6 ? 18.f : 72.f, 3600.f / reduction);
}

float CtrlStepMotor::MotorRateLimit() const
{
    return fminf(10.f, JointRateLimit() * reduction / 360.f);
}

bool CtrlStepMotor::SendPosition(float pos, float speed)
{
    if (!std::isfinite(pos) || !std::isfinite(speed) || speed < 0) return false;
    const float cap = MotorRateLimit();
    if (!(cap > 0.f)) return false;
    speed = fminf(speed,cap);
    // Per-call storage protects the frame while waiting for the CAN mailbox.
    CAN_TxHeaderTypeDef header{};
    header.StdId = (nodeID << 7) | 0x07;
    header.IDE = CAN_ID_STD;
    header.RTR = CAN_RTR_DATA;
    header.DLC = 8;
    uint8_t data[8];
    memcpy(data, &pos, 4);
    memcpy(data + 4, &speed, 4);
    return CanSendMessage(get_can_ctx(hcan), data, &header);
}


void CtrlStepMotor::SetNodeID(uint32_t _id)
{
    uint8_t mode = 0x11;
    txHeader.StdId = nodeID << 7 | mode;

    // Int to Bytes
    auto* b = (unsigned char*) &_id;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);
    canBuf[4] = 1; // Need save to EEPROM or not

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::SetCurrentLimit(float _val)
{
    uint8_t mode = 0x12;
    txHeader.StdId = nodeID << 7 | mode;

    // Float to Bytes
    auto* b = (unsigned char*) &_val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);
    canBuf[4] = 1; // Need save to EEPROM or not

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::SetVelocityLimit(float _val)
{
    if (!std::isfinite(_val) || _val <= 0.f ||
        _val > (nodeID == 6 ? .05f : MotorRateLimit())) return;
    uint8_t mode = 0x13;
    txHeader.StdId = nodeID << 7 | mode;

    // Float to Bytes
    auto* b = (unsigned char*) &_val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);
    canBuf[4] = 1; // Need save to EEPROM or not

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::SetAcceleration(float _val)
{
    uint8_t mode = 0x14;
    txHeader.StdId = nodeID << 7 | mode;

    // Float to Bytes
    auto* b = (unsigned char*) &_val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);
    canBuf[4] = 0; // Need save to EEPROM or not

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::ApplyPositionAsHome() { TryApplyPositionAsHome(); }

bool CtrlStepMotor::TryApplyPositionAsHome()
{
    uint8_t mode = 0x15;
    txHeader.StdId = nodeID << 7 | mode;

    return CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::SetEnableOnBoot(bool _enable)
{
    uint8_t mode = 0x16;
    txHeader.StdId = nodeID << 7 | mode;

    // Int to Bytes
    uint32_t val = _enable ? 1 : 0;
    auto* b = (unsigned char*) &val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);
    canBuf[4] = 1; // Need save to EEPROM or not

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::SetEnableStallProtect(bool _enable)
{
    uint8_t mode = 0x1B;
    txHeader.StdId = nodeID << 7 | mode;

    uint32_t val = _enable ? 1 : 0;
    auto* b = (unsigned char*) &val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);
    canBuf[4] = 1; // Need save to EEPROM or not

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::Reboot() { TryReboot(); }

bool CtrlStepMotor::TryReboot()
{
    uint8_t mode = 0x7f;
    txHeader.StdId = nodeID << 7 | mode;

    return CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}

uint32_t CtrlStepMotor::GetTemp()
{
    uint8_t mode = 0x25;
    txHeader.StdId = nodeID << 7 | mode;

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
    return temperature;
}

void CtrlStepMotor::EraseConfigs()
{
    uint8_t mode = 0x7e;
    txHeader.StdId = nodeID << 7 | mode;

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::SetAngle(float _angle)
{
    if (nodeID == 6 && fabsf(_angle) > 180.f) return;
    SetAngleWithVelocityLimit(_angle,MotorRateLimit());
}


float CtrlStepMotor::AngleTurns(float degrees, bool measuredHold) const
{
    const float turns = (inverseDirection ? -degrees : degrees) / 360.f * reduction;
    // Only encode a measured direct-drive hold. The old board truncates
    // turns*51200 to a signed integer. Converting the reported 53 counts to
    // degrees and back truncated to 52, leaving a persistent integral error.
    // Do not round ordinary/swept targets, off-grid readings, or other axes.
    if(!measuredHold || nodeID!=6 || reduction!=1 || !std::isfinite(turns) ||
       fabsf(turns)>.5f) return turns;
    const float counts=turns*CTRL_CIRCLE_COUNT;
    const float raw=roundf(counts);
    if(fabsf(counts-raw)>.004f || int32_t(counts)==int32_t(raw))return turns;
    float exact=raw/CTRL_CIRCLE_COUNT;
    if(int32_t(exact*CTRL_CIRCLE_COUNT)!=int32_t(raw))
        exact=nextafterf(exact,copysignf(1.f,exact));
    return int32_t(exact*CTRL_CIRCLE_COUNT)==int32_t(raw) ? exact : turns;
}

bool CtrlStepMotor::SetAngleWithVelocityLimit(float _angle, float _vel, bool measuredHold)
{
    return SendPosition(AngleTurns(_angle,measuredHold), _vel);
}


void CtrlStepMotor::UpdateAngle() { TryUpdateAngle(); }

bool CtrlStepMotor::TryUpdateAngle()
{
    uint8_t mode = 0x23;
    txHeader.StdId = nodeID << 7 | mode;

    return CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::UpdateAngleCallback(float _pos, bool _isFinished)
{
    state = _isFinished ? FINISH : RUNNING;

    float tmp = _pos / (float) reduction * 360;
    angle = inverseDirection ? -tmp : tmp;
}


void CtrlStepMotor::SetDceKp(int32_t _val)
{
    uint8_t mode = 0x17;
    txHeader.StdId = nodeID << 7 | mode;

    auto* b = (unsigned char*) &_val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);
    canBuf[4] = 1; // Need save to EEPROM or not

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::SetDceKv(int32_t _val)
{
    uint8_t mode = 0x18;
    txHeader.StdId = nodeID << 7 | mode;

    auto* b = (unsigned char*) &_val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);
    canBuf[4] = 1; // Need save to EEPROM or not

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::SetDceKi(int32_t _val)
{
    uint8_t mode = 0x19;
    txHeader.StdId = nodeID << 7 | mode;

    auto* b = (unsigned char*) &_val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);
    canBuf[4] = 1; // Need save to EEPROM or not

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void CtrlStepMotor::SetDceKd(int32_t _val)
{
    uint8_t mode = 0x1A;
    txHeader.StdId = nodeID << 7 | mode;

    auto* b = (unsigned char*) &_val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);
    canBuf[4] = 1; // Need save to EEPROM or not

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}
