#pragma once

namespace xnet {

// Releases process-owned sockets before relaunch transfers the ports.
void CloseSockets();

}  // namespace xnet
