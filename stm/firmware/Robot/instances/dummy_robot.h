#ifndef REF_STM32F4_FW_DUMMY_ROBOT_H
#define REF_STM32F4_FW_DUMMY_ROBOT_H

#include "algorithms/kinematic/6dof_kinematic.h"
#include "actuators/ctrl_step/ctrl_step.hpp"
#include "string"
#include "joint6.h"
#define ALL 0

/*
  |   PARAMS   | `current_limit` | `acceleration` | `dce_kp` | `dce_kv` | `dce_ki` | `dce_kd` |
  | ---------- | --------------- | -------------- | -------- | -------- | -------- | -------- |
  | **Joint1** | 2               | 30             | 1000     | 80       | 200      | 250      |
  | **Joint2** | 2               | 30             | 1000     | 80       | 200      | 200      |
  | **Joint3** | 2               | 30             | 1500     | 80       | 200      | 250      |
  | **Joint4** | 2               | 30             | 1000     | 80       | 200      | 250      |
  | **Joint5** | 2               | 30             | 1000     | 80       | 200      | 250      |
  | **Joint6** | 2               | 30             | 1000     | 80       | 200      | 250      |
 */


class DummyHand
{
public:
    uint8_t nodeID = 7;
    float maxCurrent = 0.7;


    DummyHand(CAN_HandleTypeDef* _hcan, uint8_t _id);


    void SetAngle(float _angle);
    void SetMaxCurrent(float _val);
    void SetEnable(bool _enable);


    // Communication protocol definitions
    auto MakeProtocolDefinitions()
    {
        return make_protocol_member_list(
            make_protocol_function("set_angle", *this, &DummyHand::SetAngle, "angle"),
            make_protocol_function("set_enable", *this, &DummyHand::SetEnable, "enable"),
            make_protocol_function("set_current_limit", *this, &DummyHand::SetMaxCurrent, "current")
        );
    }


private:
    CAN_HandleTypeDef* hcan;
    uint8_t canBuf[8];
    CAN_TxHeaderTypeDef txHeader;
    float minAngle = 0;
    float maxAngle = 45;
};


class DummyRobot
{
public:
    explicit DummyRobot(CAN_HandleTypeDef* _hcan);
    ~DummyRobot();


    enum CommandMode
    {
        COMMAND_TARGET_POINT_SEQUENTIAL = 1,
        COMMAND_TARGET_POINT_INTERRUPTABLE,
        COMMAND_CONTINUES_TRAJECTORY,
        COMMAND_MOTOR_TUNING
    };


    class TuningHelper
    {
    public:
        explicit TuningHelper(DummyRobot* _context) : context(_context)
        {
        }

        void SetTuningFlag(uint8_t _flag);
        void Tick(uint32_t _timeMillis);
        void SetFreqAndAmp(float _freq, float _amp);


        // Communication protocol definitions
        auto MakeProtocolDefinitions()
        {
            return make_protocol_member_list(
                make_protocol_function("set_tuning_freq_amp", *this,
                                       &TuningHelper::SetFreqAndAmp, "freq", "amp"),
                make_protocol_function("set_tuning_flag", *this,
                                       &TuningHelper::SetTuningFlag, "flag")
            );
        }


    private:
        DummyRobot* context;
        float time = 0;
        uint8_t tuningFlag = 0;
        float frequency = 1;
        float amplitude = 1;
    };
    TuningHelper tuningHelper = TuningHelper(this);


    // This is the pose when power on.
    const DOF6Kinematic::Joint6D_t REST_POSE = {0, -75, 180, 0, 0, 0};
    const float DEFAULT_JOINT_SPEED = 45;  // original speed setting
    const DOF6Kinematic::Joint6D_t DEFAULT_JOINT_ACCELERATION_BASES = {150, 100, 100, 200, 200, 100};
    const float DEFAULT_JOINT_ACCELERATION_LOW = 10;    // 0~100
    const float DEFAULT_JOINT_ACCELERATION_HIGH = 65;  // 0~100
    const CommandMode DEFAULT_COMMAND_MODE = COMMAND_TARGET_POINT_INTERRUPTABLE;


    DOF6Kinematic::Joint6D_t currentJoints = REST_POSE;
    DOF6Kinematic::Joint6D_t targetJoints = REST_POSE;
    DOF6Kinematic::Joint6D_t initPose = REST_POSE;
    DOF6Kinematic::Pose6D_t currentPose6D = {};
    volatile uint8_t jointsStateFlag = 0b00000000;
    CommandMode commandMode = DEFAULT_COMMAND_MODE;
    CtrlStepMotor* motorJ[7] = {nullptr};
    DummyHand* hand = {nullptr};


    void Init();
    void RefControlTick();
    bool RefCommand(const char* cmd, StreamSink& reply, uint32_t lineEpoch);
    const char* ConsoleStartAction(const char* cmd, uint32_t lineEpoch);
    void RefCurrent(uint8_t id, float amps);
    void RefWristOffset(int32_t counts, bool wellFormed);
    void RefInvalidCurrent(uint8_t id);
    bool RefNativeEnter();
    void RefNativeLeave();
    bool RefMaintenance();
    bool RefSelfTest() const;
    bool RefMotionBlocked() const;
    void RefCancel();
    void RefInvalidate();
    bool RefSettled() const;
    volatile bool RefReady = false;
    void RefBusError() { busError = true; }
    bool ReadJoints(DOF6Kinematic::Joint6D_t& q) const;
    bool StartPreset(bool rest);
    bool StartCalibration();
    bool CalibrationFault() const { return calibrationFault; }
    bool MoveJ(float _j1, float _j2, float _j3, float _j4, float _j5, float _j6);
    bool MoveL(float _x, float _y, float _z, float _a, float _b, float _c);
    bool MoveJIndependent(const J6Packet& packet);
    void TransmitTarget();
    void SetJointSpeed(float _speed);
    void SetJointAcceleration(float _acc);
    void UpdateJointAngles();
    void UpdateJointAnglesCallback(uint8_t id);
    void UpdateJointPose6D();
    void Reboot();
    void SetEnable(bool _enable);
    void SetRGBEnable(bool _enable);
    bool GetRGBEnabled();
    void SetRGBMode(uint32_t mode);
    uint32_t GetRGBMode();
    void CalibrateHomeOffset();
    void Homing();
    void Resting();
    bool IsMoving();
    bool IsEnabled();
    enum class ConsoleSetting { Mode, Kp, Ki, Kd, Reboot };
    const char* ConsoleConfigure(ConsoleSetting op, uint32_t value, uint32_t node, uint32_t lineEpoch);
    void ConsoleDisable(StreamSink& channel, uint32_t lineEpoch, bool expired);
    bool DisableSent() const { return disableSent; }
    void SetCommandMode(uint32_t _mode);


    // Communication protocol definitions
    auto MakeProtocolDefinitions()
    {
        return make_protocol_member_list(
            make_protocol_function("calibrate_home_offset", *this, &DummyRobot::CalibrateHomeOffset),
            make_protocol_function("homing", *this, &DummyRobot::Homing),
            make_protocol_function("resting", *this, &DummyRobot::Resting),
            make_protocol_object("joint_1", motorJ[1]->MakeProtocolDefinitions()),
            make_protocol_object("joint_2", motorJ[2]->MakeProtocolDefinitions()),
            make_protocol_object("joint_3", motorJ[3]->MakeProtocolDefinitions()),
            make_protocol_object("joint_4", motorJ[4]->MakeProtocolDefinitions()),
            make_protocol_object("joint_5", motorJ[5]->MakeProtocolDefinitions()),
            make_protocol_object("joint_6", motorJ[6]->MakeProtocolDefinitions()),
            make_protocol_object("joint_all", motorJ[ALL]->MakeProtocolDefinitions()),
            make_protocol_object("hand", hand->MakeProtocolDefinitions()),
            make_protocol_function("reboot", *this, &DummyRobot::Reboot),
            make_protocol_function("set_enable", *this, &DummyRobot::SetEnable, "enable"),
            make_protocol_function("set_rgb_enable", *this, &DummyRobot::SetRGBEnable, "enable"),
            make_protocol_function("set_rgb_mode", *this, &DummyRobot::SetRGBMode, "mode"),
            make_protocol_function("move_j", *this, &DummyRobot::MoveJ, "j1", "j2", "j3", "j4", "j5", "j6"),
            make_protocol_function("move_l", *this, &DummyRobot::MoveL, "x", "y", "z", "a", "b", "c"),
            make_protocol_function("set_joint_speed", *this, &DummyRobot::SetJointSpeed, "speed"),
            make_protocol_function("set_joint_acc", *this, &DummyRobot::SetJointAcceleration, "acc"),
            make_protocol_function("set_command_mode", *this, &DummyRobot::SetCommandMode, "mode"),
            make_protocol_object("tuning", tuningHelper.MakeProtocolDefinitions())
        );
    }


    class CommandHandler
    {
    public:
        explicit CommandHandler(DummyRobot* _context) : context(_context)
        {
            osMessageQueueAttr_t attr{};
            attr.cb_mem = &queueControl;
            attr.cb_size = sizeof(queueControl);
            attr.mq_mem = storage;
            attr.mq_size = sizeof(storage);
            commandFifo = osMessageQueueNew(16, sizeof(Item), &attr);
        }

        uint32_t Push(const char* line, size_t length, StreamSink& reply, uint32_t startEpoch);
        uint32_t Epoch() const { return context->epoch; }
        void ProcessNext(uint32_t timeout);
        void ClearFifo();
        bool Empty() const { return commandFifo && !osMessageQueueGetCount(commandFifo); }
        bool Available() const { return commandFifo != nullptr; }
        bool EmergencyStop();

    private:
        // Store decoded J6 values, so the 111-byte text frame never goes
        // through a 64-byte legacy buffer. No pointers to caller-owned text.
        struct Item {
            uint32_t epoch;
            StreamSink* j6Reply;  // USB/UART sinks have static lifetime
            union {
                char legacy[64];
                J6Packet packet;
            };
        };
        bool Prepare(const Item& item);
        DummyRobot* context;
        StaticQueue_t queueControl{};
        alignas(Item) uint8_t storage[16 * sizeof(Item)]{};
        osMessageQueueId_t commandFifo;
    };
    CommandHandler commandHandler = CommandHandler(this);


private:
    CAN_HandleTypeDef* hcan;
    float jointSpeed = DEFAULT_JOINT_SPEED;
    float jointSpeedRatio = 1;
    DOF6Kinematic::Joint6D_t dynamicJointSpeeds = {1, 1, 1, 1, 1, 1};
    DOF6Kinematic* dof6Solver;
    // A recursive task mutex serializes plan publication, 6-frame CAN batches
    // and cancellation. The CAN receive ISR never takes this mutex.
    osMutexId_t motionMutex = nullptr;
    volatile uint32_t epoch = 0;
    volatile uint32_t revision = 0;
    volatile bool isEnabled = false;
    volatile bool independent = false;
    volatile bool firstBatch = false;
    volatile bool repeatFirstBatch = false;
    void LoadGears();
    bool GearReady() const;
    bool LegacyGear() const;
    bool GearCommand(const char* cmd, StreamSink& reply, uint32_t lineEpoch);
    bool gearNeedsDisable = false;
    bool measuredHold = false;
    uint32_t startedAt = 0;
    uint32_t travelBudgetMs = 0;
    bool TimedOut() const;
    bool disableSent = false;
    volatile bool calibration = false;
    volatile bool calibrationFault = false;
    volatile bool busError = false;
    unsigned calibrationStep = 0;
    uint32_t calibrationAt = 0;
    void CalibrationTick(uint32_t now);
    volatile bool maintenance = false;
    uint8_t nativeUsers = 0;
    uint32_t idleFrom = 0;
    uint32_t lastEnable = 0;
    bool Plan(const DOF6Kinematic::Joint6D_t& q, bool rest);
    bool RefSnapshot(bool consume);
    void RefPollCurrents();
    volatile uint8_t receivedMask = 0;
    volatile uint32_t receivedTick[6]{};
    bool FeedbackFresh() const;
    bool ValidTarget(const DOF6Kinematic::Joint6D_t& q) const;
    void Publish(const DOF6Kinematic::Joint6D_t& q, const DOF6Kinematic::Joint6D_t& v, bool perAxis,bool ordinary=false);
    void HoldMeasured();
    bool SendBatch(bool holding = false);
    bool GoPreset(const DOF6Kinematic::Joint6D_t& q, bool calibrating = false);
    bool isRGBEnabled = false;
    uint32_t rgbMode = 0;
};


#endif //REF_STM32F4_FW_DUMMY_ROBOT_H
