#include "SatisfactoryAIModule.h"
#include "AIHttpServer.h"

void FSatisfactoryAIModule::StartupModule()
{
    HttpServer = MakeUnique<FAIHttpServer>(8090);
    HttpServer->Start();
}

void FSatisfactoryAIModule::ShutdownModule()
{
    if (HttpServer.IsValid())
    {
        HttpServer->Stop();
        HttpServer.Reset();
    }
}

IMPLEMENT_MODULE(FSatisfactoryAIModule, SatisfactoryAI)
