#pragma once

// The command-line client: sends a parsed command to the running Speecher
// over the local socket and prints its answer.

#include "app/CommandLine.h"

#include <memory>

namespace speecher {

class SingleInstancePlatform;
struct IpcRequest;
struct IpcResponse;
enum class IpcCommandResult;

// Sends the decision's command to a running instance, or starts one detached
// when there is none. Needs a running QCoreApplication for the socket.
int runCliCommand(const CommandLineDecision &decision,
                  const std::shared_ptr<const SingleInstancePlatform> &platform);

// Sends request to a Speecher that may still be starting: tries again until
// one listens or waitMs has passed. Blocks, so only a process that does nothing
// else may call it.
IpcCommandResult sendRequestOnceListening(const IpcRequest &request, IpcResponse *response, int waitMs, int timeoutMs,
                                          const std::shared_ptr<const SingleInstancePlatform> &platform,
                                          QString *error = nullptr);

} // namespace speecher
