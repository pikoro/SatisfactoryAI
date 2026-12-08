#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

class AFGBuildable;
class AFGCharacterPlayer;
class AFGResourceNode;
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
    FAIResponse ExecuteCraft(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteBuild(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteConfigure(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteConnectBelt(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteConnectWire(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteMilestoneSelect(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteMilestonePay(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteMilestoneLaunch();
    FAIResponse ExecuteWait(const TSharedPtr<FJsonObject>& Body);
    FAIResponse ExecuteCamera(const TSharedPtr<FJsonObject>& Body);

private:
    UWorld* GetGameWorld() const;
    AFGCharacterPlayer* GetPrimaryPioneer(UWorld* World) const;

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
    AFGResourceNode* FindResourceNodeById(UWorld* World, const FString& NodeId) const;

    // Inventory helpers
    static TSharedPtr<FJsonObject> SerializeInventory(UFGInventoryComponent* Inventory);
    static bool HasInventoryItems(UFGInventoryComponent* Inventory, const TArray<struct FItemAmount>& Required, FString& OutMissing);
    static void RemoveInventoryItems(UFGInventoryComponent* Inventory, const TArray<struct FItemAmount>& Items);
    static void AddInventoryItems(UFGInventoryComponent* Inventory, const TArray<struct FItemAmount>& Items);

    // Serialization helpers
    static TSharedPtr<FJsonObject> MakeVectorJson(const FVector& Vec);
    static FVector ReadVectorJson(const TSharedPtr<FJsonObject>& Obj, const FVector& Fallback = FVector::ZeroVector);
};
