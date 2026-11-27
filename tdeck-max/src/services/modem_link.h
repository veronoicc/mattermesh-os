#pragma once
#include <functional>
#include <string>
#include "services/modem_engine.h"
// Internal: the bridge between services/modem.cpp (owns the engine, its lock and the task) and services/lte.cpp (the sockets). Not an application API: use services/lte.h.
namespace device {
namespace modem_link {
// Queues the command and blocks the calling task up to waitMs for its result; false on timeout or failure. Any task but the modem task.
bool exec(modem::Cmd c,uint32_t waitMs,std::string &reply);
// Runs f with the engine lock held; false (f not called) before modemBegin().
bool withEngine(const std::function<void(modem::Engine&)> &f);
// The engine without taking the lock: ONLY inside a Cmd::done callback, which the modem task already runs under the lock.
modem::Engine *engineInDone();
}
}
