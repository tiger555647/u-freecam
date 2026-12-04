#include "freecam/module.hpp"
#include "freecam/freecam.hpp"

#include "umod/core.hpp"
#include "umod/debug/guard.hpp"
#include "umod/debug/logger.hpp"
#include "umod/runtime/helper/input.hpp"
#include "umod/utype/unity_engine/time.hpp"
#include "user/config.hpp"

#include <optional>

using namespace std::chrono_literals;

namespace freecam
{
    using namespace umod::UTYPE::unity_engine;
    using namespace umod::unity_runtime::helper;
    using namespace umod::debug;

    using namespace user_config;

    using enum user_config::freecam::keybind::Key;

    namespace
    {
        static umod::core::player_loop::Handle playerLoop{};
        static std::optional<FreeCamera> freeCam{};

        // A fault inside the engine while the mod was running (unsupported game/Unity version). We survive it, but
        // after a few of them the mod stops touching the engine for the rest of the process.
        constexpr int kMaxFaults = 3;
        static int faultCount = 0;
    }

    static void runImpl()
    {
        // if (freeCam && !helper::isCurrentFreeCamera())
        // {
        //     freeCam->disable();
        //     freeCam = std::nullopt;
        // }

        if (InputUtils::GetKeyDown(speed_gear::keybind::ToggleFreeze))
        {
            if (Time::GetTimeScale() <= 0)
            {
                logger::info("Set timescale: 1");
                Time::SetTimeScale(1);
            }
            else
            {
                logger::info("Set timescale: 0");
                Time::SetTimeScale(0);
            }
            std::this_thread::sleep_for(100ms); // For MockLoop use
        }
        if (InputUtils::GetKeyDown(speed_gear::keybind::SpeedUp))
        {
            logger::info("Set timescale: +=1");
            Time::SetTimeScale(Time::GetTimeScale() + 1);
            std::this_thread::sleep_for(100ms); // For MockLoop use
        }
        if (InputUtils::GetKeyDown(speed_gear::keybind::SpeedDown))
        {
            logger::info("Set timescale: -=1");
            Time::SetTimeScale(Time::GetTimeScale() - 1);

            std::this_thread::sleep_for(100ms); // For MockLoop use
        }
        if (InputUtils::GetKeyDown(user_config::freecam::keybind::ToggleFreeCam))
        {
            if (freeCam)
            {
                freeCam->disable();
                freeCam = std::nullopt;
            }
            else
            {
                freeCam = FreeCamera::create(user_config::freecam::Mode);
                if (!freeCam->enable()) // enable() already cleaned up after itself
                {
                    logger::error("Freecam could not start in this game; see messages above");
                    freeCam = std::nullopt;
                }
            }
            return;
        }

        if (freeCam) freeCam->update();
    }

    static void run()
    {
        if (faultCount >= kMaxFaults) return;

        if (umod::debug::guard::run(runImpl)) return;

        ++faultCount;
        logger::error("Freecam: engine call crashed (signal {}), fault {}/{}. The mod was stopped to keep the game alive.",
                      umod::debug::guard::lastSignal(), faultCount, kMaxFaults);
        // Do not call into the engine to clean up (it just faulted); drop our bookkeeping only.
        freeCam = std::nullopt;
        if (faultCount >= kMaxFaults) logger::error("Freecam disabled for the rest of this session");
    }

    void load() { playerLoop = umod::core::player_loop::attach(run); }

    void unload() { playerLoop.dettach(); }
}
