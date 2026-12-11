#include "utils/network_abi.h"
#include <engine2/isource2server.h>
#include <engine2/inetworkserverservice.h>
#include <khook.hpp>

int main()
{
    return KHook::GetVtableIndex(&ISource2Server::GameFrame) != 20 ||
           KHook::GetVtableIndex(&INetworkServerService::StartupServer) != 27;
}
