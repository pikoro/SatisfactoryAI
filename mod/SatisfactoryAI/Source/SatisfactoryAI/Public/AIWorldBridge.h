#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

class AActor;
class AFGBuildable;
class AFGCharacterPlayer;
class AFGResourceNode;
class AFGResourceNodeBase;
class UFGInventoryComponent;
class UFGItemDescriptor;
class UFGRecipe;
class UFGSchematic;
class UWorld;

struct FAIResponse
{
    int32 StatusCode = 200;
    FString JsonBody;

    static FAIResponse Ok(const FString& Message, TSharedPtr<FJsonObject> Data = nullptr);
    static FAIResponse Error(int32 StatusCode, const FString& ErrorMessage);
};

/**
 * GameThread bridge between the HTTP server and Satisfactory's FactoryGame subsystems.
 *
 * Supports both:
 *  - Dedicated Server (NM_DedicatedServer): AI uses its own virtual anchor actor & inventory
 *    so human observers can join with vanilla clients and fly/record freely without interference.
 *  - Single-player / Listen Server: AI operates via the local pioneer.
 *
 * Every public method MUST be called on ENamedThreads::GameThread.
 */
class FAIWorldBridge
{
public:
    FAIWorldBridge() = default;

    // Read endpoints
    FAIResponse BuildWorldState();

    // Action endpoints
    FAIResponse ExecuteMine(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteGather(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteCraft(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteBuild(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteDismantle(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteConfigure(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteConnectBelt(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteConnectPipe(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteConnectRail(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteConnectWire(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteTrainTimetable(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteSinkBuy(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteFicsmasCalendar(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteResetFuse();
    FAIResponse ExecuteMilestoneSelect(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteMilestonePay(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteMilestoneLaunch();
    FAIResponse ExecuteElevatorPay(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteElevatorLaunch();
    FAIResponse ExecuteDropPodOpen(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteMapMarker(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteMapReveal(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteMamResearch(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteMamClaimHardDrive(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteMove(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteWait(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteCamera(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteChat(const TSharedPtr<FJsonObject>& Body);

private:
    // Dedicated-server AI pioneer / anchor (replicated visible character)
    TWeakObjectPtr<AActor> AIAgentActor;
    TWeakObjectPtr<UFGInventoryComponent> AIInventory;

    UWorld* GetGameWorld() const;
    static bool IsDedicatedServer(UWorld* World);
    static void EnforcePassiveCreatureHostility(UWorld* World);
    bool IsAIAgentActor(const AActor* Actor) const;
    AFGCharacterPlayer* GetPrimaryPioneer(UWorld* World) const;

    // Unified AI actor/inventory accessors (dedicated server vs. standalone)
    AActor* EnsureAIAgentActor(UWorld* World);
    AActor* GetAIOwnerActor(UWorld* World);
    UFGInventoryComponent* GetAIInventory(UWorld* World);
    FVector GetAIPosition(UWorld* World);
    void SetAIPosition(UWorld* World, const FVector& NewLocation, const FVector* LookAtTarget = nullptr);
    static FVector SnapToGround(UWorld* World, const FVector& Location, const AActor* IgnoreActor = nullptr, float ZOffset = 95.0f);

    // Friendly name helpers
    static FString NormalizeClassName(const UClass* Class);
    static FString ItemShortName(TSubclassOf<UFGItemDescriptor> ItemClass);
    static FString RecipeShortName(TSubclassOf<UFGRecipe> RecipeClass);
    static FString SchematicShortName(TSubclassOf<UFGSchematic> SchematicClass);

    // Lookup helpers
    TSubclassOf<UFGRecipe> FindUnlockedRecipeByName(UWorld* World, const FString& Name) const;
    TSubclassOf<UFGRecipe> FindBuildableRecipeByType(UWorld* World, const FString& BuildableType) const;
    TSubclassOf<UFGSchematic> FindAvailableSchematicByName(UWorld* World, const FString& Name) const;
    AFGBuildable* FindBuildingById(UWorld* World, const FString& BuildingId) const;
    AFGResourceNodeBase* FindResourceNodeById(UWorld* World, const FString& NodeId) const;

    // Inventory helpers
    static TSharedPtr<FJsonObject> SerializeInventory(UFGInventoryComponent* Inventory);
    static bool HasInventoryItems(UFGInventoryComponent* Inventory, const TArray<struct FItemAmount>& Required, FString& OutMissing);
    static void RemoveInventoryItems(UFGInventoryComponent* Inventory, const TArray<struct FItemAmount>& Items);
    static void AddInventoryItems(UFGInventoryComponent* Inventory, const TArray<struct FItemAmount>& Items);

    // Serialization helpers
    static TSharedPtr<FJsonObject> MakeVectorJson(const FVector& Vec);
    static FVector ReadVectorJson(const TSharedPtr<FJsonObject>& Obj, const FVector& Fallback = FVector::ZeroVector);
};
