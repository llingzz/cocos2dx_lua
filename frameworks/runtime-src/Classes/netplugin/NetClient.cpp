#include "netplugin.h"

#include "cocos2d.h"

namespace cocos2d
{
namespace plugin
{

NetClient* NetClient::s_Instance = nullptr;

NetClient::NetClient()
{
}

NetClient::~NetClient()
{
    end();
}

NetClient* NetClient::create()
{
    if (s_Instance == nullptr)
    {
        NetClient* client = new NetClient();
        if (client != nullptr && client->init())
        {
            s_Instance = client;
            return client;
        }
        CC_SAFE_DELETE(client);
    }
    return s_Instance;
}

NetClient* NetClient::getInstance()
{
    return create();
}

void NetClient::destroyInstance()
{
    if (s_Instance == nullptr)
    {
        return;
    }

    NetClient* client = s_Instance;
    s_Instance = nullptr;
    delete client;
}

bool NetClient::init()
{
    MCNetPump::instance().start();
    Director::getInstance()->getScheduler()->scheduleUpdate(this, 0, false);
    return true;
}

MCClientDelegate* NetClient::createClient(const char* host, const char* port)
{
    return MCClientFactory::createClient(host, port);
}

void NetClient::end()
{
    Director::getInstance()->getScheduler()->unscheduleUpdate(this);
}

void NetClient::update(float t)
{
    CC_UNUSED_PARAM(t);
    MCNetPump::instance().tick();
}

}  // namespace plugin
}  // namespace cocos2d
