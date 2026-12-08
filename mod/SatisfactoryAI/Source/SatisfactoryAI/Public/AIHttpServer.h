#pragma once

#include "AIWorldBridge.h"
#include "CoreMinimal.h"
#include "HttpRouteHandle.h"

class IHttpRouter;

/**
 * Local HTTP JSON server implementing spec/api_contract.md inside Satisfactory.
 * All Unreal Engine world mutations are marshaled onto the GameThread via AsyncTask.
 */
class FAIHttpServer
{
public:
    explicit FAIHttpServer(uint32 InPort = 8090);
    ~FAIHttpServer();

    void Start();
    void Stop();

private:
    uint32 Port;
    TSharedPtr<IHttpRouter> Router;
    TArray<FHttpRouteHandle> RouteHandles;
    TSharedPtr<FAIWorldBridge> Bridge;

    void RegisterRoutes();
    void BindPostAction(const FString& Path, TFunction<FAIResponse(FAIWorldBridge&, const TSharedPtr<FJsonObject>&)> Handler);
};
