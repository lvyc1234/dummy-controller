#include "common_inc.h"

extern DummyRobot dummy;

uint32_t AsciiMotionEpoch() { return dummy.commandHandler.Epoch(); }

static bool HandleMotion(const char* cmd, size_t len, StreamSink& reply, uint32_t epoch)
{
    if (!len) return true;
    if (j6_query(cmd, len))
    {
        // This read-only probe also works with the power stage disabled.
        Respond(reply, "ok J6/1 v=1..100 modes=1,2,3");
        return true;
    }
    const bool independent = cmd[0] == 'J';
    if (!independent && cmd[0] != '>' && cmd[0] != '&' && cmd[0] != '@') return false;
    const uint32_t free = dummy.commandHandler.Push(cmd, len, reply, epoch);
    if (independent && free == 255)
        Respond(reply, "error J6 rejected");
    else
        Respond(reply, "%u", (unsigned)free);
    return true;
}


void OnUsbAsciiCmd(const char* _cmd, size_t _len, StreamSink &_responseChannel, uint32_t epoch, bool expired)
{
    if (dummy.RefCommand(_cmd, _responseChannel, epoch)) return;
    if (!_len || (!strchr("!#J&>@",_cmd[0]) && !j6_query(_cmd,_len))){
        Respond(_responseChannel, "error unsupported command"); return;
    }
    if (dummy.RefMaintenance()) { Respond(_responseChannel,"error maintenance"); return; }
    if (dummy.CalibrationFault() && strcmp(_cmd,"!STOP") && strcmp(_cmd,"!DISABLE")) {
        Respond(_responseChannel,"error incomplete calibration - verify zero"); return;
    }
    if (HandleMotion(_cmd, _len, _responseChannel, epoch)) return;
    if (strcmp(_cmd,"!STOP") && strcmp(_cmd,"!DISABLE") && strcmp(_cmd,"#GETJPOS") &&
        strcmp(_cmd,"#GETLPOS") && (dummy.RefMotionBlocked() || !dummy.RefReady))
        { Respond(_responseChannel,"error busy"); return; }
    if (_cmd[0] == '!' )
    {
        std::string s(_cmd);
        if (s == "!STOP")
        {
            const bool sent = dummy.commandHandler.EmergencyStop();
            Respond(_responseChannel, sent ? "Stopped ok" : "error stop TX");
        } else if (s=="!START" || s=="!CALIBRATION" || s=="!HOME" || s=="!RESET")
        {
            Respond(_responseChannel,"%s",dummy.ConsoleStartAction(_cmd,epoch));
        } else if (s == "!DISABLE")
        {
            dummy.ConsoleDisable(_responseChannel, epoch, expired);
            Respond(_responseChannel, dummy.DisableSent() ? "Disabled ok" : "error disable TX");
        }
    } else if (_cmd[0] == '#')
    {
        std::string s(_cmd);
        if (s.find("GETJPOS") != std::string::npos)
        {
            DOF6Kinematic::Joint6D_t q{};
            if(!dummy.ReadJoints(q)) {Respond(_responseChannel,"error stale");return;}
            Respond(_responseChannel, "ok %.2f %.2f %.2f %.2f %.2f %.2f",
                    q.a[0], q.a[1], q.a[2], q.a[3], q.a[4], q.a[5]);
        } else if (s.find("GETLPOS") != std::string::npos)
        {
            DOF6Kinematic::Joint6D_t q{};
            if(!dummy.ReadJoints(q)) {Respond(_responseChannel,"error stale");return;}
            dummy.UpdateJointPose6D();
            Respond(_responseChannel, "ok %.2f %.2f %.2f %.2f %.2f %.2f",
                    dummy.currentPose6D.X, dummy.currentPose6D.Y,
                    dummy.currentPose6D.Z, dummy.currentPose6D.A,
                    dummy.currentPose6D.B, dummy.currentPose6D.C);
        } else if (s.find("SET_DCE_KP") != std::string::npos)
        {
            unsigned long kp = 0;
            unsigned long node = 0;
            if (sscanf(_cmd, "#SET_DCE_KP %lu %lu", &node, &kp) != 2) node = 0;
            if (node >= 1 && node <= 6){
                if (auto err=dummy.ConsoleConfigure(DummyRobot::ConsoleSetting::Kp,kp,node,epoch))
                { Respond(_responseChannel,"%s",err);return; }
                Respond(_responseChannel, "ok SET MOTOR [%lu] DCE_KP [%lu]", node, kp);
            }
            else {
                Respond(_responseChannel, "error SET MOTOR [%lu] DCE_KP [%lu] is wrong", node, kp);
            }
        } else if (s.find("SET_DCE_KI") != std::string::npos)
        {
            unsigned long kp = 0;
            unsigned long node = 0;
            if (sscanf(_cmd, "#SET_DCE_KI %lu %lu", &node, &kp) != 2) node = 0;
            if (node >= 1 && node <= 6){
                if (auto err=dummy.ConsoleConfigure(DummyRobot::ConsoleSetting::Ki,kp,node,epoch))
                { Respond(_responseChannel,"%s",err);return; }
                Respond(_responseChannel, "ok SET MOTOR [%lu] DCE_KI [%lu]", node, kp);
            }
            else {
                Respond(_responseChannel, "error SET MOTOR [%lu] DCE_KI [%lu] is wrong", node, kp);
            }
        } else if (s.find("SET_DCE_KD") != std::string::npos)
        {
            unsigned long kp = 0;
            unsigned long node = 0;
            if (sscanf(_cmd, "#SET_DCE_KD %lu %lu", &node, &kp) != 2) node = 0;
            if (node >= 1 && node <= 6){
                if (auto err=dummy.ConsoleConfigure(DummyRobot::ConsoleSetting::Kd,kp,node,epoch))
                { Respond(_responseChannel,"%s",err);return; }
                Respond(_responseChannel, "ok SET MOTOR [%lu] DCE_KD [%lu]", node, kp);
            }
            else {
                Respond(_responseChannel, "error SET MOTOR [%lu] DCE_KD [%lu] is wrong", node, kp);
            }
        } else if (s.find("REBOOT") != std::string::npos)
        {
            unsigned long node = 0;
            sscanf(_cmd, "#REBOOT %lu", &node);
            if (node >= 1 && node <= 6){
                if (auto err=dummy.ConsoleConfigure(DummyRobot::ConsoleSetting::Reboot,0,node,epoch))
                { Respond(_responseChannel,"%s",err);return; }
                Respond(_responseChannel, "ok REBOOT MOTOR [%lu]", node);
            }
            else {
                Respond(_responseChannel, "error REBOOT MOTOR [%lu] is wrong", node);
            }
        }else if (s.find("CMDMODE") != std::string::npos)
        {
            unsigned long mode;
            if (sscanf(_cmd, "#CMDMODE %lu", &mode) != 1 || mode < 1 || mode > 4)
            {
                Respond(_responseChannel, "error mode");
                return;
            }
            if (auto err=dummy.ConsoleConfigure(DummyRobot::ConsoleSetting::Mode,mode,0,epoch))
                { Respond(_responseChannel,"%s",err);return; }
            Respond(_responseChannel, "ok Set command mode to [%lu]", mode);
        } else
            Respond(_responseChannel, "error unsupported command");
    }

/*---------------------------- ↑ Add Your CMDs Here ↑ -----------------------------*/
}


void OnUart4AsciiCmd(const char* _cmd, size_t _len, StreamSink &_responseChannel, uint32_t epoch, bool expired)
{
    if (dummy.RefCommand(_cmd, _responseChannel, epoch)) return;
    if (!_len || (!strchr("!#J&>@",_cmd[0]) && !j6_query(_cmd,_len))){
        Respond(_responseChannel, "error unsupported command"); return;
    }
    if (dummy.RefMaintenance()) { Respond(_responseChannel,"error maintenance"); return; }
    if (dummy.CalibrationFault() && strcmp(_cmd,"!STOP") && strcmp(_cmd,"!DISABLE")) {
        Respond(_responseChannel,"error incomplete calibration - verify zero"); return;
    }
    if (HandleMotion(_cmd, _len, _responseChannel, epoch)) return;
    if (strcmp(_cmd,"!STOP") && strcmp(_cmd,"!DISABLE") && strcmp(_cmd,"#GETJPOS") &&
        strcmp(_cmd,"#GETLPOS") && (dummy.RefMotionBlocked() || !dummy.RefReady))
        { Respond(_responseChannel,"error busy"); return; }
    if (_cmd[0] == '!')
    {
        std::string s(_cmd);
        if (s == "!STOP")
        {
            const bool sent = dummy.commandHandler.EmergencyStop();
            Respond(_responseChannel, sent ? "Stopped ok" : "error stop TX");
        } else if (s=="!START" || s=="!CALIBRATION" || s=="!HOME" || s=="!RESET")
        {
            Respond(_responseChannel,"%s",dummy.ConsoleStartAction(_cmd,epoch));
        } else if (s == "!DISABLE")
        {
            dummy.ConsoleDisable(_responseChannel, epoch, expired);
            Respond(_responseChannel, dummy.DisableSent() ? "Disabled ok" : "error disable TX");
        }
    } else if (_cmd[0] == '#')
    {
        std::string s(_cmd);
        if (s.find("GETJPOS") != std::string::npos)
        {
            DOF6Kinematic::Joint6D_t q{};
            if(!dummy.ReadJoints(q)) {Respond(_responseChannel,"error stale");return;}
            Respond(_responseChannel, "ok %.2f %.2f %.2f %.2f %.2f %.2f",
                    q.a[0], q.a[1], q.a[2], q.a[3], q.a[4], q.a[5]);
        } else if (s.find("GETLPOS") != std::string::npos)
        {
            DOF6Kinematic::Joint6D_t q{};
            if(!dummy.ReadJoints(q)) {Respond(_responseChannel,"error stale");return;}
            dummy.UpdateJointPose6D();
            Respond(_responseChannel, "ok %.2f %.2f %.2f %.2f %.2f %.2f",
                    dummy.currentPose6D.X, dummy.currentPose6D.Y,
                    dummy.currentPose6D.Z, dummy.currentPose6D.A,
                    dummy.currentPose6D.B, dummy.currentPose6D.C);
        } else if (s.find("CMDMODE") != std::string::npos)
        {
            unsigned long mode;
            if (sscanf(_cmd, "#CMDMODE %lu", &mode) != 1 || mode < 1 || mode > 4)
            {
                Respond(_responseChannel, "error mode");
                return;
            }
            if (auto err=dummy.ConsoleConfigure(DummyRobot::ConsoleSetting::Mode,mode,0,epoch))
                { Respond(_responseChannel,"%s",err);return; }
            Respond(_responseChannel, "Set command mode to [%lu]", mode);
        } else
            Respond(_responseChannel, "error unsupported command");
    }
/*---------------------------- ↑ Add Your CMDs Here ↑ -----------------------------*/
}


void OnUart5AsciiCmd(const char* _cmd, size_t _len, StreamSink &_responseChannel)
{
    /*---------------------------- ↓ Add Your CMDs Here ↓ -----------------------------*/

/*---------------------------- ↑ Add Your CMDs Here ↑ -----------------------------*/
}
