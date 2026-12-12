#include "AIHttpServer.h"

#include "Async/Async.h"
#include "HttpPath.h"
#include "HttpServerModule.h"
#include "HttpServerRequest.h"
#include "HttpServerResponse.h"
#include "IHttpRouter.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
    EHttpServerResponseCodes ToHttpCode(int32 Code)
    {
        switch (Code)
        {
        case 200: return EHttpServerResponseCodes::Ok;
        case 400: return EHttpServerResponseCodes::BadRequest;
        case 404: return EHttpServerResponseCodes::NotFound;
        case 409: return EHttpServerResponseCodes::Conflict;
        case 501: return EHttpServerResponseCodes::NotSupported;
        case 503: return EHttpServerResponseCodes::ServiceUnavail;
        default:  return EHttpServerResponseCodes::ServerError;
        }
    }

    TUniquePtr<FHttpServerResponse> MakeResponse(const FAIResponse& Resp)
    {
        auto HttpResp = FHttpServerResponse::Create(Resp.JsonBody, TEXT("application/json"));
        HttpResp->Code = ToHttpCode(Resp.StatusCode);
        return HttpResp;
    }

    bool ParseRequestJson(const FHttpServerRequest& Request, TSharedPtr<FJsonObject>& OutJson, FString& OutError)
    {
        if (Request.Body.Num() == 0)
        {
            OutJson = MakeShared<FJsonObject>();
            return true;
        }

        FUTF8ToTCHAR Converter(reinterpret_cast<const ANSICHAR*>(Request.Body.GetData()), Request.Body.Num());
        const FString BodyStr(Converter.Length(), Converter.Get());
        TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(BodyStr);
        if (!FJsonSerializer::Deserialize(Reader, OutJson) || !OutJson.IsValid())
        {
            OutError = TEXT("Invalid JSON request body");
            return false;
        }
        return true;
    }
}

FAIHttpServer::FAIHttpServer(uint32 InPort)
    : Port(InPort)
    , Bridge(MakeShared<FAIWorldBridge>())
{
}

FAIHttpServer::~FAIHttpServer()
{
    Stop();
}

void FAIHttpServer::Start()
{
    FHttpServerModule& HttpModule = FHttpServerModule::Get();
    Router = HttpModule.GetHttpRouter(Port);
    if (!Router.IsValid())
    {
        UE_LOG(LogTemp, Error, TEXT("[SatisfactoryAI] Failed to bind HTTP router on port %u"), Port);
        return;
    }

    RegisterRoutes();
    HttpModule.StartAllListeners();
    UE_LOG(LogTemp, Log, TEXT("[SatisfactoryAI] HTTP bridge listening on 127.0.0.1:%u"), Port);
}

void FAIHttpServer::Stop()
{
    if (Router.IsValid())
    {
        for (const FHttpRouteHandle& Handle : RouteHandles)
        {
            Router->UnbindRoute(Handle);
        }
        RouteHandles.Empty();
        Router.Reset();
    }
}

void FAIHttpServer::BindPostAction(
    const FString& Path,
    TFunction<FAIResponse(FAIWorldBridge&, const TSharedPtr<FJsonObject>&)> Handler)
{
    TWeakPtr<FAIWorldBridge> WeakBridge = Bridge;
    RouteHandles.Add(Router->BindRoute(
        FHttpPath(Path),
        EHttpServerRequestVerbs::VERB_POST,
        FHttpRequestHandler::CreateLambda(
            [WeakBridge, Handler = MoveTemp(Handler)](
                const FHttpServerRequest& Request,
                const FHttpResultCallback& OnComplete)
            {
                TSharedPtr<FJsonObject> JsonBody;
                FString ParseError;
                if (!ParseRequestJson(Request, JsonBody, ParseError))
                {
                    OnComplete(MakeResponse(FAIResponse::Error(400, ParseError)));
                    return true;
                }

                AsyncTask(ENamedThreads::GameThread, [WeakBridge, Handler, JsonBody, OnComplete]()
                {
                    TSharedPtr<FAIWorldBridge> Pinned = WeakBridge.Pin();
                    if (!Pinned.IsValid())
                    {
                        OnComplete(MakeResponse(FAIResponse::Error(503, TEXT("Bridge shutting down"))));
                        return;
                    }
                    OnComplete(MakeResponse(Handler(*Pinned, JsonBody)));
                });
                return true;
            })
    ));
}

void FAIHttpServer::RegisterRoutes()
{
    RouteHandles.Add(Router->BindRoute(
        FHttpPath(TEXT("/health")),
        EHttpServerRequestVerbs::VERB_GET,
        FHttpRequestHandler::CreateLambda([](const FHttpServerRequest&, const FHttpResultCallback& OnComplete)
        {
            auto Resp = FHttpServerResponse::Create(FString(TEXT("{\"ok\":true,\"mode\":\"live_mod\"}")), FString(TEXT("application/json")));
            Resp->Code = EHttpServerResponseCodes::Ok;
            OnComplete(MoveTemp(Resp));
            return true;
        })
    ));

    TWeakPtr<FAIWorldBridge> WeakBridge = Bridge;
    RouteHandles.Add(Router->BindRoute(
        FHttpPath(TEXT("/state")),
        EHttpServerRequestVerbs::VERB_GET,
        FHttpRequestHandler::CreateLambda([WeakBridge](const FHttpServerRequest&, const FHttpResultCallback& OnComplete)
        {
            AsyncTask(ENamedThreads::GameThread, [WeakBridge, OnComplete]()
            {
                TSharedPtr<FAIWorldBridge> Pinned = WeakBridge.Pin();
                if (!Pinned.IsValid())
                {
                    OnComplete(MakeResponse(FAIResponse::Error(503, TEXT("Bridge shutting down"))));
                    return;
                }
                OnComplete(MakeResponse(Pinned->BuildWorldState()));
            });
            return true;
        })
    ));

    BindPostAction(TEXT("/mine"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteMine(Body); });
    BindPostAction(TEXT("/gather"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteGather(Body); });
    BindPostAction(TEXT("/craft"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteCraft(Body); });
    BindPostAction(TEXT("/build"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteBuild(Body); });
    BindPostAction(TEXT("/dismantle"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteDismantle(Body); });
    BindPostAction(TEXT("/configure"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteConfigure(Body); });
    BindPostAction(TEXT("/connect/belt"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteConnectBelt(Body); });
    BindPostAction(TEXT("/connect/pipe"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteConnectPipe(Body); });
    BindPostAction(TEXT("/connect/rail"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteConnectRail(Body); });
    BindPostAction(TEXT("/connect/wire"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteConnectWire(Body); });
    BindPostAction(TEXT("/train/timetable"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteTrainTimetable(Body); });
    BindPostAction(TEXT("/sink/buy"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteSinkBuy(Body); });
    BindPostAction(TEXT("/ficsmas/calendar"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteFicsmasCalendar(Body); });
    BindPostAction(TEXT("/power/reset_fuse"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>&) { return B.ExecuteResetFuse(); });
    BindPostAction(TEXT("/milestone/select"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteMilestoneSelect(Body); });
    BindPostAction(TEXT("/milestone/pay"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteMilestonePay(Body); });
    BindPostAction(TEXT("/milestone/launch"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>&) { return B.ExecuteMilestoneLaunch(); });
    BindPostAction(TEXT("/elevator/pay"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteElevatorPay(Body); });
    BindPostAction(TEXT("/elevator/launch"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>&) { return B.ExecuteElevatorLaunch(); });
    BindPostAction(TEXT("/drop_pod/open"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteDropPodOpen(Body); });
    BindPostAction(TEXT("/map/marker"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteMapMarker(Body); });
    BindPostAction(TEXT("/map/reveal"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteMapReveal(Body); });
    BindPostAction(TEXT("/mam/research"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteMamResearch(Body); });
    BindPostAction(TEXT("/mam/claim_hard_drive"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteMamClaimHardDrive(Body); });
    BindPostAction(TEXT("/move"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteMove(Body); });
    BindPostAction(TEXT("/wait"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteWait(Body); });
    BindPostAction(TEXT("/camera"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteCamera(Body); });
    BindPostAction(TEXT("/chat"), [](FAIWorldBridge& B, const TSharedPtr<FJsonObject>& Body) { return B.ExecuteChat(Body); });
}
