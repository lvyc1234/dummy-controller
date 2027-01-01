#include "communication.hpp"
#include "dummy_robot.h"


#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {
struct Critical {
    Critical() { taskENTER_CRITICAL(); }
    ~Critical() { taskEXIT_CRITICAL(); }
};

struct MotionLock {
    osMutexId_t mutex;
    explicit MotionLock(osMutexId_t m) :
        mutex(m && osMutexAcquire(m, osWaitForever) == osOK ? m : nullptr) {}
    ~MotionLock() { if (mutex) osMutexRelease(mutex); }
    explicit operator bool() const { return mutex != nullptr; }
    MotionLock(const MotionLock&) = delete;
    MotionLock& operator=(const MotionLock&) = delete;
};
}
static bool StudioParserSelfTest();
#include "ref_runtime.inc"
#include "gear_control.inc"
inline float AbsMaxOf6(DOF6Kinematic::Joint6D_t _joints, uint8_t &_index)
{
    float max = -1;
    for (uint8_t i = 0; i < 6; i++)
    {
        if (abs(_joints.a[i]) > max)
        {
            max = abs(_joints.a[i]);
            _index = i;
        }
    }

    return max;
}


DummyRobot::DummyRobot(CAN_HandleTypeDef* _hcan) :
    hcan(_hcan)
{
    osMutexAttr_t attributes{};
    attributes.attr_bits = osMutexRecursive | osMutexPrioInherit;
    motionMutex = osMutexNew(&attributes);
    motorJ[ALL] = new CtrlStepMotor(_hcan, 0, false, 1, -180, 180);
    motorJ[1] = new CtrlStepMotor(_hcan, 1, false, 50, -170, 170);
    motorJ[2] = new CtrlStepMotor(_hcan, 2, true, 50, -75, 90);
    motorJ[3] = new CtrlStepMotor(_hcan, 3, true, 50, 35, 180);
    motorJ[4] = new CtrlStepMotor(_hcan, 4, true, 50, -180, 180);
    motorJ[5] = new CtrlStepMotor(_hcan, 5, true, 50, -100, 100);
    motorJ[6] = new CtrlStepMotor(_hcan, 6, true, 30, -180, 180);
    hand = new DummyHand(_hcan, 7);

    dof6Solver = new DOF6Kinematic(0.134f, 0.035f, 0.146f, 0.117f, 0.052f, 0.0625f);
}


DummyRobot::~DummyRobot()
{
    for (int j = 0; j <= 6; j++)
        delete motorJ[j];

    delete hand;
    delete dof6Solver;
}


void DummyRobot::Init()
{
    LoadGears();
    idleFrom = HAL_GetTick();
    SetCommandMode(DEFAULT_COMMAND_MODE);
    SetJointSpeed(DEFAULT_JOINT_SPEED);
}


void DummyRobot::Reboot()
{
    motorJ[ALL]->Reboot();
    osDelay(500); // waiting for all joints done
    HAL_NVIC_SystemReset();
}


bool DummyRobot::FeedbackFresh() const
{
    Critical section;
    const uint32_t now = HAL_GetTick();
    if (receivedMask != 0x7e) return false;
    for (unsigned i = 0; i < 6; ++i)
        if (uint32_t(now - receivedTick[i]) > 100) return false;
    return true;
}

bool DummyRobot::ValidTarget(const DOF6Kinematic::Joint6D_t& q) const
{
    for (unsigned i = 0; i < 6; ++i)
        if (!std::isfinite(q.a[i]) || q.a[i] < motorJ[i+1]->angleLimitMin ||
            q.a[i] > motorJ[i+1]->angleLimitMax) return false;
    return true;
}

void DummyRobot::Publish(const DOF6Kinematic::Joint6D_t& q,
                         const DOF6Kinematic::Joint6D_t& v, bool perAxis,bool ordinary)
{
    Critical section;
    if(ordinary && !runtime.jog.started && isEnabled && !calibration && !nativeUsers &&
       motorJ[6]->reduction==1){
        bool solo=true;
        for(unsigned j=0;j<5;++j)
            if(fabsf(q.a[j]-currentJoints.a[j])>.05f)solo=false;
        runtime.jog.trigger(HAL_GetTick(),currentJoints.a[5],q.a[5],solo);
    }
    targetJoints = q;
    measuredHold = false;
    dynamicJointSpeeds = v;
    independent = perAxis;
    firstBatch = true;
    repeatFirstBatch = false;
    jointsStateFlag = 0;
    ++revision;
}

void DummyRobot::HoldMeasured()
{
    // Do not divide by zero or recall a previous target if measured J2 is
    // slightly outside the normal command envelope. This is a hold only.
    // Retain the low joint-space hold limits (0.72 deg/s, J6 1.8 deg/s).
    DOF6Kinematic::Joint6D_t v{};
    for (unsigned i=0; i<6; ++i)
        v.a[i] = (i==5 ? .005f : .002f) * motorJ[i+1]->reduction;
    Critical section;
    Publish(currentJoints, v, false);
    measuredHold = true;
    travelBudgetMs = 0;
}

bool DummyRobot::TimedOut() const
{
    // Unsigned elapsed time is valid across tick wrap. A completed J6 move
    // remains a hold, not an expiring command.
    return travelBudgetMs && uint32_t(HAL_GetTick() - startedAt) > travelBudgetMs;
}

bool DummyRobot::SendBatch(bool holding)
{
    // Caller owns motionMutex. Never hold an IRQ mask while waiting for CAN.
    bool complete = true;
    for (int j = 1; j <= 6; ++j)
    {
        if (!holding && busError) return false;
        if (holding && (!(receivedMask & (1u<<j)) || HAL_GetTick()-receivedTick[j-1]>50)) {
            complete=false; // no last-known pose replay after link loss
            continue;
        }
        const float command=targetJoints.a[j-1];
        const bool exact=measuredHold;
        if (!motorJ[j]->SetAngleWithVelocityLimit(command - initPose.a[j - 1],
                                                  dynamicJointSpeeds.a[j - 1], exact))
        {
            if (!holding) return false;
            complete = false;  // still attempt a hold on the remaining axes
        } else if (j==6) {
            ++runtime.wristSent;
            runtime.wristSentAt=HAL_GetTick();
            runtime.wristPosition=motorJ[6]->AngleTurns(command-initPose.a[5],exact);
            runtime.wristVelocity=fminf(dynamicJointSpeeds.a[5],motorJ[6]->MotorRateLimit());
        }
    }

    if (firstBatch)
    {
        // A 0x07 reply may still contain the FINISH flag of the old target.
        // When cancelling a pending move at the measured position, even a
        // late reply from that transmission may satisfy the angle test.
        // In that case re-arm after one further complete CAN batch.
        Critical section;
        jointsStateFlag = 0;
        firstBatch = repeatFirstBatch;
        repeatFirstBatch = false;
    }
    return complete;
}

void DummyRobot::TransmitTarget()
{
    MotionLock lock(motionMutex);
    if (!lock || !isEnabled || commandMode == COMMAND_MOTOR_TUNING) return;
    if (RefMotionBlocked() || busError) return;
    if (!FeedbackFresh() || TimedOut())
    {
        commandHandler.EmergencyStop();
        return;
    }
    if (!IsMoving()) travelBudgetMs = 0;
    if (!SendBatch()) commandHandler.EmergencyStop();
}

static bool NearMeasuredHold(const DOF6Kinematic::Joint6D_t& q,
                             const DOF6Kinematic::Joint6D_t& measured)
{
    for (unsigned i=0; i<6; ++i)
        if (fabsf(q.a[i]-measured.a[i])>.10f) return false;
    return true;
}

bool DummyRobot::MoveJIndependent(const J6Packet& packet)
{
    MotionLock lock(motionMutex);
    if (!lock || !isEnabled || RefMotionBlocked() || commandMode == COMMAND_MOTOR_TUNING || !FeedbackFresh()) return false;
    DOF6Kinematic::Joint6D_t q{}, v{};
    for (unsigned i = 0; i < 6; ++i)
    {
        const float setting = packet.speed[i];
        if (!std::isfinite(setting) || setting < 1.f || setting > 100.f) return false;
        q.a[i] = packet.angle[i];
        // Positive motor rev/s. Direction is encoded in the absolute position.
        // No common arrival time, no change to the saved legacy jointSpeed.
        const auto& motor = *motorJ[i+1];
        const float rate = fminf(setting * .72f, motor.JointRateLimit());
        if (!(rate > 0.f)) return false;
        v.a[i] = rate * motor.reduction / 360.f * jointSpeedRatio;
    }
    if (!ValidTarget(q) || q.a[1] < -73.f) return false;
    // Bound a wait even if a stalled drive keeps reporting RUNNING.
    // Allow twice the nominal travel time of the slowest axis plus 2 s.
    DOF6Kinematic::Joint6D_t measured{};
    { Critical section; measured=currentJoints; }
    const bool replacing = commandMode==COMMAND_TARGET_POINT_INTERRUPTABLE &&
        travelBudgetMs && NearMeasuredHold(q,measured);
    float longest = 0.f;
    for (unsigned i = 0; i < 6; ++i)
    {
        const float time = fabsf(q.a[i] - measured.a[i]) * motorJ[i+1]->reduction /
                           (360.f * v.a[i]);
        if (time > longest) longest = time;
    }
    startedAt = HAL_GetTick();
    travelBudgetMs = 2000u + uint32_t(ceilf(longest * 2000.f));
    Publish(q, v, true,true);
    repeatFirstBatch = replacing;
    return true;
}

bool DummyRobot::MoveJ(float _j1, float _j2, float _j3, float _j4, float _j5, float _j6)
{
    MotionLock lock(motionMutex);
    const DOF6Kinematic::Joint6D_t q(_j1, _j2, _j3, _j4, _j5, _j6);
    if (!lock || !isEnabled || RefMotionBlocked() || !FeedbackFresh()) return false;
    return Plan(q, false);
}

bool DummyRobot::Plan(const DOF6Kinematic::Joint6D_t& input, bool rest)
{
    auto q=input;
    if (!ValidTarget(q) || (!rest && q.a[1] < -73.f) ||
        !std::isfinite(jointSpeed) || jointSpeed <= 0.f) return false;
    DOF6Kinematic::Joint6D_t delta{}, v{};
    DOF6Kinematic::Joint6D_t measured{};
    { Critical section; measured=currentJoints; }
    delta = q - measured;
    float time = 0.0f;
    for (unsigned i=0;i<6;++i) {
        float rate = fminf(jointSpeed * .72f, motorJ[i+1]->JointRateLimit() * jointSpeedRatio);
        if (i == 5 && calibration) rate = fminf(rate, 2.f * jointSpeedRatio);
        if (!(rate > 0.f)) return false;
        time = fmaxf(time, fabsf(delta.a[i]) / rate);
    }
    if (!std::isfinite(time) || time > 1800.f) return false;
    for (unsigned i=0;i<6;++i) {
        const float speed = time > 0.f ? fabsf(delta.a[i])*motorJ[i+1]->reduction/(360.f*time) : 0.f;
        v.a[i] = fmaxf(speed, 1.f/51200.f);
    }
    const bool replacing = commandMode==COMMAND_TARGET_POINT_INTERRUPTABLE &&
        !rest && !calibration &&
        travelBudgetMs && NearMeasuredHold(q,measured);
    if (replacing) {
        // A zero displacement at the encoder does not imply that the drive's
        // internal position ramp has reached it. For interrupted short moves
        // avoid crawling back at one count/s. Do not increase the user limit.
        const float hold = fminf(jointSpeed,2.f) * .002f * motorJ[6]->reduction;
        v.a[5] = fmaxf(v.a[5], hold);
    }
    const uint32_t submitted=HAL_GetTick();
    startedAt = submitted;
    travelBudgetMs = 2000u + uint32_t(ceilf(time*2000.f));
    Publish(q, v, false,!rest);
    repeatFirstBatch = replacing;
    return true;
}

bool DummyRobot::MoveL(float _x, float _y, float _z, float _a, float _b, float _c)
{
    DOF6Kinematic::Pose6D_t pose6D(_x, _y, _z, _a, _b, _c);
    DOF6Kinematic::IKSolves_t ikSolves{};
    DOF6Kinematic::Joint6D_t lastJoint6D{};

    dof6Solver->SolveIK(pose6D, lastJoint6D, ikSolves);

    bool valid[8];
    int validCnt = 0;

    for (int i = 0; i < 8; i++)
    {
        valid[i] = true;

        for (int j = 1; j <= 6; j++)
        {
            if (ikSolves.config[i].a[j - 1] > motorJ[j]->angleLimitMax ||
                ikSolves.config[i].a[j - 1] < motorJ[j]->angleLimitMin)
            {
                valid[i] = false;
                continue;
            }
        }

        if (valid[i]) validCnt++;
    }

    if (validCnt)
    {
        float min = 1000;
        uint8_t indexConfig = 0, indexJoint = 0;
        for (int i = 0; i < 8; i++)
        {
            if (valid[i])
            {
                for (int j = 0; j < 6; j++)
                    lastJoint6D.a[j] = ikSolves.config[i].a[j];
                DOF6Kinematic::Joint6D_t tmp = currentJoints - lastJoint6D;
                float maxAngle = AbsMaxOf6(tmp, indexJoint);
                if (maxAngle < min)
                {
                    min = maxAngle;
                    indexConfig = i;
                }
            }
        }

        return MoveJ(ikSolves.config[indexConfig].a[0], ikSolves.config[indexConfig].a[1],
                     ikSolves.config[indexConfig].a[2], ikSolves.config[indexConfig].a[3],
                     ikSolves.config[indexConfig].a[4], ikSolves.config[indexConfig].a[5]);
    }

    return false;
}

void DummyRobot::UpdateJointAngles()
{
    MotionLock lock(motionMutex);
    if (!lock || isEnabled || maintenance || (calibration && calibrationStep>=1)) return;
    // Poll each node explicitly. A broadcast can cause all six to reply at
    // once and obscure a missing axis during the pre-enable feedback check.
    for (unsigned id = 1; id <= 6; ++id) motorJ[id]->UpdateAngle();
}


void DummyRobot::UpdateJointAnglesCallback(uint8_t id)
{
    // ISR: update only the axis actually reporting, never manufacture a
    // six-axis completion from five cached FINISH bits and one new reply.
    const unsigned i = id - 1;
    const float position = motorJ[id]->angle + initPose.a[i];
    if (!std::isfinite(position) || position < motorJ[id]->angleLimitMin - 5.f ||
        position > motorJ[id]->angleLimitMax + 5.f) return;
    currentJoints.a[i] = position;
    if(id==6) ++runtime.wristReplies;
    receivedTick[i] = HAL_GetTick();
    receivedMask |= (1u << id);
    runtime.positions |= (1u << id);
    if (motorJ[id]->state == CtrlStepMotor::FINISH &&
        (!firstBatch && fabsf(position - targetJoints.a[i]) <= 0.10f))
        jointsStateFlag |= (1u << id);
    else
        jointsStateFlag &= ~(1u << id);
}


void DummyRobot::SetJointSpeed(float _speed)
{
    MotionLock lock(motionMutex);
    if (!lock || !std::isfinite(_speed)) return;
    if (_speed < 0)_speed = 0;
    else if (_speed > 100) _speed = 100;

    jointSpeed = _speed * jointSpeedRatio;
}


void DummyRobot::SetJointAcceleration(float _acc)
{
    if (RefMotionBlocked() || !std::isfinite(_acc)) return;
    if (_acc < 0)_acc = 0;
    else if (_acc > 100) _acc = 100;

    for (int i = 1; i <= 6; i++)
        motorJ[i]->SetAcceleration(_acc / 100 * DEFAULT_JOINT_ACCELERATION_BASES.a[i - 1]);
}


bool DummyRobot::ReadJoints(DOF6Kinematic::Joint6D_t& q) const {
    Critical section;
    if (!FeedbackFresh()) return false;
    q=currentJoints;
    return true;
}

// The operator physically places the arm at L before this legacy command.
// 0x15 persists only a single-turn offset and also commits other drive settings.
// Use a RAM transform for L and write the offset only once, at verified rest.
void DummyRobot::CalibrateHomeOffset() { StartCalibration(); }

bool DummyRobot::StartCalibration() {
    MotionLock lock(motionMutex);
    if (!lock || !LegacyGear() || !RefReady || RefMotionBlocked() || busError || runtime.dceIncomplete ||
        !FeedbackFresh() || !runtime.stationary || (isEnabled && !RefSettled())) return false;
    RefInvalidate();
    commandHandler.ClearFifo();
    isEnabled=false;
    disableSent=false;
    runtime.offset.closed=true;
    gearNeedsDisable=true;
    if(!motorJ[ALL]->TryEnable(true)) return false;
    calibration=true;
    calibrationStep=0;
    calibrationAt=HAL_GetTick();
    { Critical section; runtime.maSeen=0; }
    return true;
}

void DummyRobot::CalibrationTick(uint32_t now) {
    if(calibrationStep==3) {
        // Joint boards are restarting. No further motion or bus traffic.
        if(now-calibrationAt>=500) HAL_NVIC_SystemReset();
        return;
    }
    if(calibrationStep==2) {
        if(now-calibrationAt<750) return;
        if(!motorJ[ALL]->TryReboot()) { commandHandler.EmergencyStop(); return; }
        calibrationStep=3;
        calibrationAt=now;
        return;
    }
    if(!FeedbackFresh()) { commandHandler.EmergencyStop(); return; }
    // 0x12 changes boardConfig even if the save flag is clear. Never overwrite
    // the owner's current limits during calibration. Monitor the commanded
    // current instead. This software trip is not a hardware current clamp.
    for(unsigned id=2;id<=3;++id) {
        CAN_TxHeaderTypeDef h{};
        h.StdId=(id<<7)|0x21; h.IDE=CAN_ID_STD; h.RTR=CAN_RTR_DATA; h.DLC=8;
        uint8_t buf[8]{};
        if(busError || !CanSendMessage(get_can_ctx(hcan),buf,&h) ||
           ((now-calibrationAt>=50 || calibrationStep==1) &&
            (!(runtime.maSeen&(1u<<id)) || HAL_GetTick()-runtime.maTick[id-1]>50 ||
             fabsf(runtime.ma[id-1])>500.f))) {
            commandHandler.EmergencyStop(); return;
        }
    }
    if(calibrationStep==0) {
        if(now-calibrationAt<500) return;
        if(!runtime.stationary){ commandHandler.EmergencyStop(); return; }
        {
            Critical section;
            const DOF6Kinematic::Joint6D_t home(0,0,90,0,0,0);
            initPose=home-(currentJoints-initPose);
            currentJoints=home;
        }
        calibrationStep=1;
        calibrationAt=now;
        if(!GoPreset(REST_POSE,true)) commandHandler.EmergencyStop();
        return;
    }
    if(TimedOut() || !SendBatch()) { commandHandler.EmergencyStop(); return; }
    if(IsMoving()) { calibrationAt=now; return; }
    if(now-calibrationAt<500 || !runtime.stationary) return;
    // No replay of a hold target after changing the drive coordinate frame.
    calibrationStep=2;
    calibrationAt=now;
    if(!motorJ[ALL]->TryApplyPositionAsHome()) commandHandler.EmergencyStop();
}

bool DummyRobot::StartPreset(bool rest) {
    return GoPreset(rest ? REST_POSE : DOF6Kinematic::Joint6D_t(0,0,90,0,0,0));
}

bool DummyRobot::GoPreset(const DOF6Kinematic::Joint6D_t& q, bool calibrating)
{
    uint32_t version;
    {
        MotionLock lock(motionMutex);
        if (!lock || !RefReady || maintenance || !FeedbackFresh() ||
            (calibrating ? !calibration : (RefMotionBlocked() || !isEnabled))) return false;
        if (!calibrating) commandHandler.ClearFifo();
        const float saved = jointSpeed;
        SetJointSpeed(10);
        const bool ok = Plan(q, true);
        jointSpeed = saved;
        if (!ok) return false;
        version = revision;
        if (!SendBatch()) commandHandler.EmergencyStop();
    }
    return revision == version;
}

void DummyRobot::Homing()
{
    GoPreset({0, 0, 90, 0, 0, 0});
}

void DummyRobot::Resting()
{
    GoPreset(REST_POSE);
}


void DummyRobot::SetEnable(bool _enable)
{
    MotionLock lock(motionMutex);
    if (!lock) return;
    if (!_enable)
    {
        runtime.jog.finish("DISABLE");
        RefCancel();
        if(calibration && calibrationStep) calibrationFault=true;
        calibration = false;
        idleFrom = HAL_GetTick();
        isEnabled = false;
        commandHandler.ClearFifo();
        HoldMeasured();
        disableSent = motorJ[ALL]->TryEnable(false);
        gearNeedsDisable = !disableSent;
        return;
    }
    if (!GearReady() || !RefReady || RefMotionBlocked() || busError || isEnabled || runtime.dceIncomplete || !FeedbackFresh()) return;
    gearNeedsDisable=true;
    lastEnable = HAL_GetTick();
    // Never reuse a current sample from a previous enable or calibration.
    {
        Critical section;
        runtime.maSeen=runtime.currents=runtime.positions=runtime.maBad=0;
        runtime.pollGroup=0;
        runtime.stationary=false;
        runtime.stillSince=lastEnable;
        for(unsigned j=0;j<6;++j) runtime.ma[j]=0;
    }
    // No implicit return to the last trajectory on first enable or restart.
    commandHandler.ClearFifo();
    HoldMeasured();
    disableSent = false;
    runtime.offset.closed=true;
    isEnabled = motorJ[ALL]->TryEnable(true);
    if(isEnabled && ++runtime.session==0) ++runtime.session;
}

void DummyRobot::SetRGBEnable(bool _enable)
{
    isRGBEnabled = _enable;
}

bool DummyRobot::GetRGBEnabled()
{
    return isRGBEnabled;
}

void DummyRobot::SetRGBMode(uint32_t mode)
{
    rgbMode = mode;
}

uint32_t DummyRobot::GetRGBMode()
{
    return rgbMode;
}

void DummyRobot::UpdateJointPose6D()
{
    dof6Solver->SolveFK(currentJoints, currentPose6D);
    currentPose6D.X *= 1000; // m -> mm
    currentPose6D.Y *= 1000; // m -> mm
    currentPose6D.Z *= 1000; // m -> mm
}


bool DummyRobot::IsMoving()
{
    return jointsStateFlag != 0b1111110;
}


bool DummyRobot::IsEnabled()
{
    return isEnabled;
}


void DummyRobot::SetCommandMode(uint32_t _mode)
{
    if (_mode < COMMAND_TARGET_POINT_SEQUENTIAL ||
        _mode > COMMAND_MOTOR_TUNING)
        return;

    MotionLock lock(motionMutex);
    if (!lock) return;
    if (RefMotionBlocked()) return;
    if (commandMode != _mode)
    {
        commandHandler.ClearFifo();
        if (independent)
        {
            HoldMeasured();
            if (isEnabled && !SendBatch()) commandHandler.EmergencyStop();
        }
    }
    float original = jointSpeed / jointSpeedRatio;
    commandMode = static_cast<CommandMode>(_mode);

    switch (commandMode)
    {
        case COMMAND_TARGET_POINT_SEQUENTIAL:
        case COMMAND_TARGET_POINT_INTERRUPTABLE:
            jointSpeedRatio = 1;
            SetJointAcceleration(DEFAULT_JOINT_ACCELERATION_LOW);
            break;
        case COMMAND_CONTINUES_TRAJECTORY:
            SetJointAcceleration(DEFAULT_JOINT_ACCELERATION_HIGH);
            jointSpeedRatio = 0.3;
            break;
        case COMMAND_MOTOR_TUNING:
            break;
    }
    jointSpeed = original * jointSpeedRatio;
}


DummyHand::DummyHand(CAN_HandleTypeDef* _hcan, uint8_t
_id) :
    nodeID(_id), hcan(_hcan)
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


void DummyHand::SetAngle(float _angle)
{
    if (_angle > 30)_angle = 30;
    if (_angle < 0)_angle = 0;

    uint8_t mode = 0x02;
    txHeader.StdId = 7 << 7 | mode;

    // Float to Bytes
    auto* b = (unsigned char*) &_angle;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void DummyHand::SetMaxCurrent(float _val)
{
    if (_val > 1)_val = 1;
    if (_val < 0)_val = 0;

    uint8_t mode = 0x01;
    txHeader.StdId = 7 << 7 | mode;

    // Float to Bytes
    auto* b = (unsigned char*) &_val;
    for (int i = 0; i < 4; i++)
        canBuf[i] = *(b + i);

    CanSendMessage(get_can_ctx(hcan), canBuf, &txHeader);
}


void DummyHand::SetEnable(bool _enable)
{
    if (_enable)
        SetMaxCurrent(maxCurrent);
    else
        SetMaxCurrent(0);
}



static bool CopyLegacyLine(char (&dest)[64], const char* line, size_t length, bool usb)
{
    if (!length || length >= sizeof(dest)) return false;
    // DummyStudio terminates the sixth slider value with a comma before LF.
    // Keep all other forms (including a trailing comma after speed) strict.
    if (usb && line[0] == '&' && line[length - 1] == ',') {
        unsigned separators = 0;
        for (size_t i = 1; i < length; ++i) if (line[i] == ',') ++separators;
        if (separators == 6) --length;
    }
    memcpy(dest, line, length);
    dest[length] = 0;
    return true;
}

uint32_t DummyRobot::CommandHandler::Push(const char* line, size_t length, StreamSink& reply, uint32_t startEpoch)
{
    if (!commandFifo || !length || memchr(line, 0, length) ||
        (line[0]!='J' && line[0]!='&' && line[0]!='>' && line[0]!='@')) return 255;
    Item item{};
    item.epoch = startEpoch;
    if (line[0] == 'J')
    {
        if (!j6_parse(line, length, &item.packet)) return 255;
        item.j6Reply = &reply;
    }
    else
    {
        if (!CopyLegacyLine(item.legacy, line, length,
                            reply.channelType == StreamSink::CHANNEL_TYPE_USB)) return 255;
    }
    MotionLock lock(context->motionMutex);
    if (!lock || !context->IsEnabled() || context->RefMotionBlocked() || item.epoch != context->epoch ||
        context->commandMode == COMMAND_MOTOR_TUNING ||
        (item.j6Reply && !context->FeedbackFresh())) return 255;
    if (osMessageQueuePut(commandFifo, &item, 0U, 0U) != osOK) return 255;
    return osMessageQueueGetSpace(commandFifo);
}

bool DummyRobot::CommandHandler::EmergencyStop()
{
    MotionLock lock(context->motionMutex);
    if (!lock) return false;
    runtime.jog.finish("STOP");
    const bool wasEnabled = context->isEnabled || (context->calibration && context->calibrationStep<2);
    if(context->calibration && context->calibrationStep) context->calibrationFault=true;
    context->RefCancel();
    context->calibration = false;
    context->idleFrom = HAL_GetTick();
    context->isEnabled = false;
    ClearFifo();
    context->HoldMeasured();
    // A drive can switch into position control on 0x07. Never send that
    // command while already stopped or explicitly disabled.
    return !wasEnabled || context->SendBatch(true);
}

// Accept the original 6 coordinates, with or without a 7th speed. Refuse an
// extra field instead of interpreting a malformed multi-axis move as single-speed.
static bool LegacyValues(const char* p, float (&values)[7], bool& hasSpeed)
{
    for (unsigned i = 0; i < 7; ++i)
    {
        char* end = nullptr;
        const float value = strtof(p, &end);
        if (p == end || !std::isfinite(value)) return false;
        values[i] = value;
        while (*end == ' ' || *end == '\t') ++end;
        if (!*end)
        {
            hasSpeed = i == 6;
            return i == 5 || (hasSpeed && value > 0.f && value <= 100.f);
        }
        if (*end != ',') return false;
        p = end + 1;
    }
    return false;
}

// Pure parser check at boot. Never enqueue a command or touch any drive.
static bool StudioParserSelfTest()
{
    constexpr char sample[] = "&0,0,90,0,0,2.5,";
    char line[64];
    float q[7]{};
    bool speed = true;
    return CopyLegacyLine(line, sample, sizeof(sample)-1, true) &&
           LegacyValues(line+1, q, speed) && !speed && q[0]==0 && q[1]==0 &&
           q[2]==90 && q[3]==0 && q[4]==0 && q[5]==2.5f &&
           CopyLegacyLine(line, sample, sizeof(sample)-1, false) &&
           !LegacyValues(line+1, q, speed);
}

bool DummyRobot::CommandHandler::Prepare(const Item& item)
{
    if (item.j6Reply) return context->MoveJIndependent(item.packet);
    const char prefix = item.legacy[0];
    if (prefix != '&' && prefix != '>' && prefix != '@') return false;
    float f[7]{};
    bool hasSpeed = false;
    if (!LegacyValues(item.legacy + 1, f, hasSpeed)) return false;
    const float previous = context->jointSpeed;
    if (hasSpeed) context->SetJointSpeed(f[6]);
    const bool valid = prefix == '@' ?
        context->MoveL(f[0], f[1], f[2], f[3], f[4], f[5]) :
        context->MoveJ(f[0], f[1], f[2], f[3], f[4], f[5]);
    if (!valid) context->jointSpeed = previous;
    return valid;
}

void DummyRobot::CommandHandler::ProcessNext(uint32_t timeout)
{
    Item item{};
    if (!commandFifo) { osDelay(100); return; }
    if (osMessageQueueGet(commandFifo, &item, nullptr, timeout) != osOK) return;
    bool accepted = false;
    bool wait = false;
    uint32_t version = 0;
    {
        MotionLock lock(context->motionMutex);
        if (!lock || item.epoch != context->epoch || !context->IsEnabled() ||
            context->RefMotionBlocked()) return;
        accepted = Prepare(item);
        if (accepted)
        {
            version = context->revision;
            wait = context->commandMode != COMMAND_TARGET_POINT_INTERRUPTABLE &&
                   (item.j6Reply || item.legacy[0] != '@');
            if (wait && !context->SendBatch())
            {
                EmergencyStop();
                accepted = false;
            }
        }
    }

    // Do not block USB, UART, STOP, or the periodic controller while waiting.
    if (accepted && wait)
    {
        while (item.epoch == context->epoch && version == context->revision &&
               context->IsEnabled() && context->IsMoving())
            osDelay(5);
        MotionLock lock(context->motionMutex);
        accepted = lock && item.epoch == context->epoch && version == context->revision &&
                   context->IsEnabled();
        if (accepted && item.j6Reply && (!context->FeedbackFresh() || context->TimedOut() ||
                                         context->IsMoving()))
        {
            EmergencyStop();
            accepted = false;
        }
    }
    if (item.j6Reply)
        Respond(*item.j6Reply, !accepted ? "error J6 cancelled" :
                (wait ? "ok J6 done" : "ok J6 accepted"));
    else
    {
        Respond(*usbStreamOutputPtr, accepted ? "ok" : "error motion");
        Respond(*uart4StreamOutputPtr, accepted ? "ok" : "error motion");
    }
}

void DummyRobot::CommandHandler::ClearFifo()
{
    ++context->epoch; // also invalidate work popped before a STOP/disable/mode change
    if (commandFifo) osMessageQueueReset(commandFifo);
}

void DummyRobot::TuningHelper::SetTuningFlag(uint8_t _flag)
{
    tuningFlag = _flag;
}


void DummyRobot::TuningHelper::Tick(uint32_t _timeMillis)
{
    MotionLock lock(context->motionMutex);
    if(!lock || context->commandMode!=COMMAND_MOTOR_TUNING ||
       !context->IsEnabled() || context->RefMotionBlocked())return;
    time += PI * 2 * frequency * (float) _timeMillis / 1000.0f;
    float delta = amplitude * sinf(time);

    for (int i = 1; i <= 6; i++)
        if (tuningFlag & (1 << (i - 1)))
            context->motorJ[i]->SetAngleWithVelocityLimit(delta, i == 6 ? 0.005f : 0.25f);
}


void DummyRobot::TuningHelper::SetFreqAndAmp(float _freq, float _amp)
{
    if (_freq > 5)_freq = 5;
    else if (_freq < 0.1) _freq = 0.1;
    if (_amp > 50)_amp = 50;
    else if (_amp < 1) _amp = 1;

    frequency = _freq;
    amplitude = _amp;
}
