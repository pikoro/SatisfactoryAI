#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

class FAIHttpServer;

class FSatisfactoryAIModule : public IModuleInterface
{
public:
    virtual void StartupModule() override;
    virtual void ShutdownModule() override;

private:
    TUniquePtr<FAIHttpServer> HttpServer;
};
