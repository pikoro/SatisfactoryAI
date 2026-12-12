#include "AIWorldBridge.h"

#include "Buildables/FGBuildable.h"
#include "Buildables/FGBuildableConveyorBelt.h"
#include "Buildables/FGBuildableFactory.h"
#include "Buildables/FGBuildableGeneratorFuel.h"
#include "Buildables/FGBuildableManufacturer.h"
#include "Buildables/FGBuildableResourceExtractor.h"
#include "Buildables/FGBuildableStorage.h"
#include "Buildables/FGBuildableWire.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FGCharacterPlayer.h"
#include "FGChatManager.h"
#include "FGCircuitConnectionComponent.h"
#include "FGCircuitSubsystem.h"
#include "FGCreatureSubsystem.h"
#include "FGDismantleInterface.h"
#include "FGDropPod.h"
#include "FGFactoryConnectionComponent.h"
#include "FGFoliageRemovalSubsystem.h"
#include "FGFoliageResourceUserData.h"
#include "FGGamePhaseManager.h"
#include "FGInventoryComponent.h"
#include "FGItemPickup.h"
#include "FGHardDrive.h"
#include "FGMapManager.h"
#include "FGMapMarker.h"
#include "FGResearchManager.h"
#include "FGResearchTree.h"
#include "FGResearchTreeNode.h"
#include "FGPipeConnectionComponent.h"
#include "FGPipeConnectionComponentHyper.h"
#include "Buildables/FGBuildableRailroadStation.h"
#include "Buildables/FGBuildableTrainPlatformCargo.h"
#include "Buildables/FGBuildableSplitterSmart.h"
#include "Buildables/FGBuildableDroneStation.h"
#include "Buildables/FGBuildablePortalBase.h"
#include "FGCalendarRewards.h"
#include "FGDroneStationInfo.h"
#include "FGEventSubsystem.h"
#include "FGFallingGiftBundle.h"
#include "FGRailroadSubsystem.h"
#include "FGRailroadTimeTable.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "FGResourceSinkSubsystem.h"
#include "FGTrain.h"
#include "FGTrainStationIdentifier.h"
#include "FGUnlockSubsystem.h"
#include "Hologram/FGRailroadTrackHologram.h"
#include "Resources/FGAnyUndefinedDescriptor.h"
#include "Resources/FGNoneDescriptor.h"
#include "Resources/FGOverflowDescriptor.h"
#include "Resources/FGResourceNodeBase.h"
#include "Resources/FGWildCardDescriptor.h"
#include "Unlocks/FGUnlock.h"
#include "Unlocks/FGUnlockGiveItem.h"
#include "FGPlayerController.h"
#include "FGPlayerState.h"
#include "FGPowerCircuit.h"
#include "FGPowerConnectionComponent.h"
#include "FGPowerInfoComponent.h"
#include "FGRecipe.h"
#include "FGRecipeManager.h"
#include "FGSchematic.h"
#include "FGSchematicManager.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "Hologram/FGBuildableHologram.h"
#include "Hologram/FGConveyorBeltHologram.h"
#include "Hologram/FGHologram.h"
#include "Hologram/FGPipelineHologram.h"
#include "Hologram/FGResourceExtractorHologram.h"
#include "Hologram/FGWireHologram.h"
#include "FGConstructDisqualifier.h"
#include "Resources/FGBuildingDescriptor.h"
#include "Resources/FGItemDescriptor.h"
#include "Resources/FGResourceDeposit.h"
#include "Resources/FGResourceNode.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
    FString SerializeJson(const TSharedPtr<FJsonObject>& Obj)
    {
        FString Output;
        const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Output);
        FJsonSerializer::Serialize(Obj.ToSharedRef(), Writer);
        return Output;
    }

    FString PurityToString(EResourcePurity Purity)
    {
        switch (Purity)
        {
        case EResourcePurity::RP_Inpure: return TEXT("impure");
        case EResourcePurity::RP_Normal: return TEXT("normal");
        case EResourcePurity::RP_Pure:   return TEXT("pure");
        default:                         return TEXT("normal");
        }
    }
}

FAIResponse FAIResponse::Ok(const FString& Message, TSharedPtr<FJsonObject> Data)
{
    TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
    Root->SetBoolField(TEXT("ok"), true);
    Root->SetStringField(TEXT("message"), Message);
    Root->SetObjectField(TEXT("data"), Data.IsValid() ? Data : MakeShared<FJsonObject>());
    return { 200, SerializeJson(Root) };
}

FAIResponse FAIResponse::Error(int32 StatusCode, const FString& ErrorMessage)
{
    TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
    Root->SetBoolField(TEXT("ok"), false);
    Root->SetStringField(TEXT("error"), ErrorMessage);
    return { StatusCode, SerializeJson(Root) };
}

UWorld* FAIWorldBridge::GetGameWorld() const
{
    if (!GEngine)
    {
        return nullptr;
    }
    for (const FWorldContext& Context : GEngine->GetWorldContexts())
    {
        if ((Context.WorldType == EWorldType::Game || Context.WorldType == EWorldType::PIE) && Context.World())
        {
            return Context.World();
        }
    }
    return nullptr;
}

bool FAIWorldBridge::IsDedicatedServer(UWorld* World)
{
    return World && World->GetNetMode() == NM_DedicatedServer;
}

void FAIWorldBridge::EnforcePassiveCreatureHostility(UWorld* World)
{
    if (!World)
    {
        return;
    }
    for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
    {
        APlayerController* PC = It->Get();
        if (!PC)
        {
            continue;
        }
        if (AFGPlayerState* FGPS = Cast<AFGPlayerState>(PC->PlayerState))
        {
            if (FGPS->GetCreatureHostility() != EPlayerHostilityMode::PHM_Passive)
            {
                FGPS->SetCreatureHostility(EPlayerHostilityMode::PHM_Passive);
            }
        }
    }
}

bool FAIWorldBridge::IsAIAgentActor(const AActor* Actor) const
{
    if (!Actor)
    {
        return false;
    }
    if (AIAgentActor.IsValid() && Actor == AIAgentActor.Get())
    {
        return true;
    }
    return Actor->Tags.Contains(FName(TEXT("SatisfactoryAI_Pioneer")));
}

FVector FAIWorldBridge::SnapToGround(UWorld* World, const FVector& Location, const AActor* IgnoreActor, float ZOffset)
{
    if (!World)
    {
        return Location;
    }
    FHitResult GroundHit;
    FCollisionQueryParams Params(SCENE_QUERY_STAT(AIPioneerGroundTrace), false, IgnoreActor);
    if (World->LineTraceSingleByChannel(
            GroundHit,
            FVector(Location.X, Location.Y, Location.Z + 10000.0),
            FVector(Location.X, Location.Y, Location.Z - 10000.0),
            ECC_WorldStatic,
            Params))
    {
        return GroundHit.ImpactPoint + FVector(0.0, 0.0, ZOffset);
    }
    return Location;
}

AFGCharacterPlayer* FAIWorldBridge::GetPrimaryPioneer(UWorld* World) const
{
    if (!World)
    {
        return nullptr;
    }
    if (APlayerController* PC = World->GetFirstPlayerController())
    {
        if (AFGCharacterPlayer* Pioneer = Cast<AFGCharacterPlayer>(PC->GetPawn()))
        {
            if (!IsAIAgentActor(Pioneer))
            {
                return Pioneer;
            }
        }
    }
    for (TActorIterator<AFGCharacterPlayer> It(World); It; ++It)
    {
        if (!IsAIAgentActor(*It))
        {
            return *It;
        }
    }
    return nullptr;
}

AActor* FAIWorldBridge::EnsureAIAgentActor(UWorld* World)
{
    if (!World)
    {
        return nullptr;
    }
    if (AIAgentActor.IsValid() && AIAgentActor->GetWorld() == World && AIInventory.IsValid())
    {
        return AIAgentActor.Get();
    }

    // Pick initial spawn location near the HUB, or near the first human observer, or world origin
    FVector SpawnLoc = FVector::ZeroVector;
    bool bFoundSpawn = false;
    for (TActorIterator<AFGBuildable> It(World); It; ++It)
    {
        if (NormalizeClassName(It->GetClass()).Contains(TEXT("TradingPost")) ||
            NormalizeClassName(It->GetClass()).Contains(TEXT("Hub")))
        {
            SpawnLoc = It->GetActorLocation() + FVector(350.0, 0.0, 0.0);
            bFoundSpawn = true;
            break;
        }
    }
    if (!bFoundSpawn)
    {
        if (AFGCharacterPlayer* Human = GetPrimaryPioneer(World))
        {
            SpawnLoc = Human->GetActorLocation() + FVector(350.0, 0.0, 0.0);
            bFoundSpawn = true;
        }
    }
    SpawnLoc = SnapToGround(World, SpawnLoc, nullptr, 110.0f);

    // Spawn a visible, replicated AFGCharacterPlayer pioneer pawn so human players see the AI in-world
    UClass* PawnClass = AFGCharacterPlayer::StaticClass();
    if (AGameModeBase* GM = World->GetAuthGameMode())
    {
        if (GM->DefaultPawnClass && GM->DefaultPawnClass->IsChildOf(AFGCharacterPlayer::StaticClass()))
        {
            PawnClass = GM->DefaultPawnClass.Get();
        }
    }

    FActorSpawnParameters PawnParams;
    PawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;

    AFGCharacterPlayer* VisiblePioneer = Cast<AFGCharacterPlayer>(
        World->SpawnActor<APawn>(PawnClass, SpawnLoc, FRotator::ZeroRotator, PawnParams));

    if (VisiblePioneer)
    {
        VisiblePioneer->Tags.AddUnique(FName(TEXT("SatisfactoryAI_Pioneer")));
        VisiblePioneer->SetReplicates(true);
        VisiblePioneer->SetReplicateMovement(true);
        VisiblePioneer->bAlwaysRelevant = true;
        VisiblePioneer->SetActorLocation(SpawnLoc, false, nullptr, ETeleportType::TeleportPhysics);

        UFGInventoryComponent* Inv = VisiblePioneer->GetInventory();
        if (!Inv)
        {
            Inv = NewObject<UFGInventoryComponent>(VisiblePioneer, TEXT("AIInventory"));
            Inv->RegisterComponent();
        }
        if (Inv->GetSizeLinear() < 64)
        {
            Inv->Resize(64);
        }

        AIAgentActor = VisiblePioneer;
        AIInventory = Inv;
        UE_LOG(LogTemp, Log, TEXT("[SatisfactoryAI] Spawned visible replicated AI pioneer (%s) at %s"),
            *PawnClass->GetName(), *SpawnLoc.ToString());
        return VisiblePioneer;
    }

    // Fallback to virtual anchor actor if pioneer pawn spawn failed
    FActorSpawnParameters Params;
    Params.Name = TEXT("SatisfactoryAI_AgentAnchor");
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    AActor* Anchor = World->SpawnActor<AActor>(AActor::StaticClass(), SpawnLoc, FRotator::ZeroRotator, Params);
    if (!Anchor)
    {
        return nullptr;
    }

    USceneComponent* RootComp = NewObject<USceneComponent>(Anchor, TEXT("AIRoot"));
    RootComp->RegisterComponent();
    Anchor->SetRootComponent(RootComp);
    Anchor->SetActorLocation(SpawnLoc);

    UFGInventoryComponent* Inv = NewObject<UFGInventoryComponent>(Anchor, TEXT("AIInventory"));
    Inv->RegisterComponent();
    Inv->Resize(64);

    AIAgentActor = Anchor;
    AIInventory = Inv;
    UE_LOG(LogTemp, Warning, TEXT("[SatisfactoryAI] Fallback: spawned invisible AI anchor at %s"), *SpawnLoc.ToString());
    return Anchor;
}

AActor* FAIWorldBridge::GetAIOwnerActor(UWorld* World)
{
    if (!World)
    {
        return nullptr;
    }
    if (IsDedicatedServer(World))
    {
        return EnsureAIAgentActor(World);
    }
    if (AFGCharacterPlayer* Pioneer = GetPrimaryPioneer(World))
    {
        return Pioneer;
    }
    return EnsureAIAgentActor(World);
}

UFGInventoryComponent* FAIWorldBridge::GetAIInventory(UWorld* World)
{
    if (!World)
    {
        return nullptr;
    }
    if (IsDedicatedServer(World))
    {
        EnsureAIAgentActor(World);
        return AIInventory.Get();
    }
    if (AFGCharacterPlayer* Pioneer = GetPrimaryPioneer(World))
    {
        return Pioneer->GetInventory();
    }
    EnsureAIAgentActor(World);
    return AIInventory.Get();
}

FVector FAIWorldBridge::GetAIPosition(UWorld* World)
{
    if (AActor* Owner = GetAIOwnerActor(World))
    {
        return Owner->GetActorLocation();
    }
    return FVector::ZeroVector;
}

static void RevealFogOfWarCircle(UWorld* World, const FVector& WorldPos, float RadiusCm)
{
    if (!World)
    {
        return;
    }
    AFGMapManager* MapMgr = AFGMapManager::Get(World);
    if (!MapMgr)
    {
        return;
    }
    const TArray<uint8>& Raw = MapMgr->GetFogOfWarRawData();
    const int32 TotalBytes = Raw.Num();
    if (TotalBytes < 16)
    {
        return;
    }
    // Fog of war raw data is RGBA (4 bytes/pixel) or 1 byte/pixel; detect resolution safely
    int32 BytesPerPixel = 4;
    int32 Res = FMath::RoundToInt(FMath::Sqrt(static_cast<float>(TotalBytes / 4)));
    if (Res * Res * 4 != TotalBytes)
    {
        BytesPerPixel = 1;
        Res = FMath::RoundToInt(FMath::Sqrt(static_cast<float>(TotalBytes)));
        if (Res * Res != TotalBytes)
        {
            return;
        }
    }

    // Standard MASSAGE-2(A-B)b world bounds in cm
    constexpr float MinX = -324600.0f;
    constexpr float MaxX =  425300.0f;
    constexpr float MinY = -375000.0f;
    constexpr float MaxY =  375000.0f;
    const float U = FMath::Clamp((static_cast<float>(WorldPos.X) - MinX) / (MaxX - MinX), 0.0f, 1.0f);
    const float V = FMath::Clamp((static_cast<float>(WorldPos.Y) - MinY) / (MaxY - MinY), 0.0f, 1.0f);
    const float CenterPx = U * static_cast<float>(Res);
    const float CenterPy = V * static_cast<float>(Res);
    const float RadPx = FMath::Max(2.0f, (RadiusCm / (MaxX - MinX)) * static_cast<float>(Res));
    const float RadSq = RadPx * RadPx;

    TArray<uint8> Copy = Raw;
    bool bChanged = false;
    const int32 X0 = FMath::Max(0, FMath::FloorToInt(CenterPx - RadPx));
    const int32 X1 = FMath::Min(Res - 1, FMath::CeilToInt(CenterPx + RadPx));
    const int32 Y0 = FMath::Max(0, FMath::FloorToInt(CenterPy - RadPx));
    const int32 Y1 = FMath::Min(Res - 1, FMath::CeilToInt(CenterPy + RadPx));
    for (int32 py = Y0; py <= Y1; ++py)
    {
        const float dy = static_cast<float>(py) - CenterPy;
        for (int32 px = X0; px <= X1; ++px)
        {
            const float dx = static_cast<float>(px) - CenterPx;
            if (dx * dx + dy * dy <= RadSq)
            {
                const int32 Idx = (py * Res + px) * BytesPerPixel;
                for (int32 ch = 0; ch < BytesPerPixel; ++ch)
                {
                    if (Copy[Idx + ch] != 0xFF)
                    {
                        Copy[Idx + ch] = 0xFF;
                        bChanged = true;
                    }
                }
            }
        }
    }
    if (bChanged)
    {
        MapMgr->UpdateFogOfWarRawData(Copy);
    }
}

void FAIWorldBridge::SetAIPosition(UWorld* World, const FVector& NewLocation, const FVector* LookAtTarget)
{
    if (!World)
    {
        return;
    }
    // On dedicated servers, only move the AI pioneer actor so human observers are never teleported
    if (AActor* Owner = GetAIOwnerActor(World))
    {
        const FVector Snapped = SnapToGround(World, NewLocation, Owner, 95.0f);
        FRotator Rot = Owner->GetActorRotation();
        if (LookAtTarget)
        {
            FVector Dir = (*LookAtTarget) - Snapped;
            Dir.Z = 0.0;
            if (!Dir.IsNearlyZero())
            {
                Rot = FRotator(0.0f, Dir.Rotation().Yaw, 0.0f);
            }
        }
        Owner->SetActorLocationAndRotation(Snapped, Rot, false, nullptr, ETeleportType::TeleportPhysics);
        RevealFogOfWarCircle(World, Snapped, 28000.0f);
    }
}

FString FAIWorldBridge::NormalizeClassName(const UClass* Class)
{
    if (!Class)
    {
        return TEXT("Unknown");
    }
    FString Name = Class->GetName();
    Name.RemoveFromEnd(TEXT("_C"));
    Name.RemoveFromStart(TEXT("Desc_"));
    Name.RemoveFromStart(TEXT("Build_"));
    Name.RemoveFromStart(TEXT("Recipe_"));
    Name.RemoveFromStart(TEXT("Schematic_"));
    return Name;
}

FString FAIWorldBridge::ItemShortName(TSubclassOf<UFGItemDescriptor> ItemClass)
{
    return NormalizeClassName(ItemClass.Get());
}

FString FAIWorldBridge::RecipeShortName(TSubclassOf<UFGRecipe> RecipeClass)
{
    return NormalizeClassName(RecipeClass.Get());
}

FString FAIWorldBridge::SchematicShortName(TSubclassOf<UFGSchematic> SchematicClass)
{
    if (!SchematicClass)
    {
        return TEXT("");
    }
    const FText Display = UFGSchematic::GetSchematicDisplayName(SchematicClass);
    return Display.IsEmpty() ? NormalizeClassName(SchematicClass.Get()) : Display.ToString();
}

TSharedPtr<FJsonObject> FAIWorldBridge::MakeVectorJson(const FVector& Vec)
{
    TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
    Obj->SetNumberField(TEXT("x"), Vec.X);
    Obj->SetNumberField(TEXT("y"), Vec.Y);
    Obj->SetNumberField(TEXT("z"), Vec.Z);
    return Obj;
}

FVector FAIWorldBridge::ReadVectorJson(const TSharedPtr<FJsonObject>& Obj, const FVector& Fallback)
{
    if (!Obj.IsValid())
    {
        return Fallback;
    }
    return FVector(
        Obj->HasField(TEXT("x")) ? Obj->GetNumberField(TEXT("x")) : Fallback.X,
        Obj->HasField(TEXT("y")) ? Obj->GetNumberField(TEXT("y")) : Fallback.Y,
        Obj->HasField(TEXT("z")) ? Obj->GetNumberField(TEXT("z")) : Fallback.Z
    );
}

TSharedPtr<FJsonObject> FAIWorldBridge::SerializeInventory(UFGInventoryComponent* Inventory)
{
    TSharedPtr<FJsonObject> MapObj = MakeShared<FJsonObject>();
    if (!Inventory)
    {
        return MapObj;
    }

    TMap<FString, int32> Counts;
    TArray<FInventoryStack> Stacks;
    Inventory->GetInventoryStacks(Stacks);
    for (const FInventoryStack& Stack : Stacks)
    {
        if (Stack.HasItems() && Stack.Item.GetItemClass())
        {
            const FString Key = ItemShortName(Stack.Item.GetItemClass());
            Counts.FindOrAdd(Key) += Stack.NumItems;
        }
    }
    for (const auto& Pair : Counts)
    {
        MapObj->SetNumberField(Pair.Key, Pair.Value);
    }
    return MapObj;
}

bool FAIWorldBridge::HasInventoryItems(
    UFGInventoryComponent* Inventory,
    const TArray<FItemAmount>& Required,
    FString& OutMissing)
{
    if (!Inventory)
    {
        OutMissing = TEXT("AI inventory unavailable");
        return false;
    }
    for (const FItemAmount& Req : Required)
    {
        const int32 Have = Inventory->GetNumItems(Req.ItemClass);
        if (Have < Req.Amount)
        {
            OutMissing = FString::Printf(
                TEXT("Missing %s: need %d, have %d"),
                *ItemShortName(Req.ItemClass), Req.Amount, Have);
            return false;
        }
    }
    return true;
}

void FAIWorldBridge::RemoveInventoryItems(UFGInventoryComponent* Inventory, const TArray<FItemAmount>& Items)
{
    if (!Inventory)
    {
        return;
    }
    for (const FItemAmount& Item : Items)
    {
        if (Item.Amount > 0 && Item.ItemClass)
        {
            Inventory->Remove(Item.ItemClass, Item.Amount);
        }
    }
}

void FAIWorldBridge::AddInventoryItems(UFGInventoryComponent* Inventory, const TArray<FItemAmount>& Items)
{
    if (!Inventory)
    {
        return;
    }
    for (const FItemAmount& Item : Items)
    {
        if (Item.Amount > 0 && Item.ItemClass)
        {
            FInventoryStack Stack(Item.Amount, Item.ItemClass);
            Inventory->AddStack(Stack, true);
        }
    }
}

TSubclassOf<UFGRecipe> FAIWorldBridge::FindUnlockedRecipeByName(UWorld* World, const FString& Name) const
{
    AFGRecipeManager* RecipeMgr = AFGRecipeManager::Get(World);
    if (!RecipeMgr)
    {
        return nullptr;
    }
    TArray<TSubclassOf<UFGRecipe>> Recipes;
    RecipeMgr->GetAllAvailableRecipes(Recipes);
    for (TSubclassOf<UFGRecipe> Recipe : Recipes)
    {
        if (!Recipe)
        {
            continue;
        }
        if (RecipeShortName(Recipe).Equals(Name, ESearchCase::IgnoreCase) ||
            UFGRecipe::GetRecipeName(Recipe).ToString().Equals(Name, ESearchCase::IgnoreCase) ||
            Recipe->GetPathName().Contains(Name))
        {
            return Recipe;
        }
    }
    return nullptr;
}

TSubclassOf<UFGRecipe> FAIWorldBridge::FindBuildableRecipeByType(UWorld* World, const FString& BuildableType) const
{
    AFGRecipeManager* RecipeMgr = AFGRecipeManager::Get(World);
    if (!RecipeMgr)
    {
        return nullptr;
    }
    TArray<TSubclassOf<UFGRecipe>> Recipes;
    RecipeMgr->GetAllAvailableRecipes(Recipes);
    for (TSubclassOf<UFGRecipe> Recipe : Recipes)
    {
        if (!Recipe)
        {
            continue;
        }
        const TArray<FItemAmount> Products = UFGRecipe::GetProducts(Recipe);
        for (const FItemAmount& Prod : Products)
        {
            if (Prod.ItemClass && ItemShortName(Prod.ItemClass).Equals(BuildableType, ESearchCase::IgnoreCase))
            {
                return Recipe;
            }
        }
        if (RecipeShortName(Recipe).Equals(BuildableType, ESearchCase::IgnoreCase))
        {
            return Recipe;
        }
    }
    return nullptr;
}

TSubclassOf<UFGSchematic> FAIWorldBridge::FindAvailableSchematicByName(UWorld* World, const FString& Name) const
{
    AFGSchematicManager* SchematicMgr = AFGSchematicManager::Get(World);
    if (!SchematicMgr)
    {
        return nullptr;
    }
    TArray<TSubclassOf<UFGSchematic>> Schematics;
    SchematicMgr->GetAvailableSchematicsOfTypes({ ESchematicType::EST_Milestone }, Schematics);
    for (TSubclassOf<UFGSchematic> Schematic : Schematics)
    {
        if (!Schematic)
        {
            continue;
        }
        if (SchematicShortName(Schematic).Equals(Name, ESearchCase::IgnoreCase) ||
            NormalizeClassName(Schematic.Get()).Equals(Name, ESearchCase::IgnoreCase))
        {
            return Schematic;
        }
    }
    return nullptr;
}

AFGBuildable* FAIWorldBridge::FindBuildingById(UWorld* World, const FString& BuildingId) const
{
    if (!World)
    {
        return nullptr;
    }
    for (TActorIterator<AFGBuildable> It(World); It; ++It)
    {
        if (It->GetName().Equals(BuildingId, ESearchCase::IgnoreCase))
        {
            return *It;
        }
    }
    return nullptr;
}

AFGResourceNodeBase* FAIWorldBridge::FindResourceNodeById(UWorld* World, const FString& NodeId) const
{
    if (!World)
    {
        return nullptr;
    }
    for (TActorIterator<AFGResourceNodeBase> It(World); It; ++It)
    {
        if (It->GetName().Equals(NodeId, ESearchCase::IgnoreCase))
        {
            return *It;
        }
    }
    return nullptr;
}

// ============================================================================
// GET /state
// ============================================================================
FAIResponse FAIWorldBridge::BuildWorldState()
{
    UWorld* World = GetGameWorld();
    if (!World)
    {
        return FAIResponse::Error(503, TEXT("No active game world loaded"));
    }

    const bool bDedicated = IsDedicatedServer(World);
    EnforcePassiveCreatureHostility(World);
    UFGInventoryComponent* Inventory = GetAIInventory(World);
    const FVector AILoc = GetAIPosition(World);

    AFGSchematicManager* SchematicMgr = AFGSchematicManager::Get(World);
    AFGRecipeManager* RecipeMgr = AFGRecipeManager::Get(World);
    AFGCircuitSubsystem* CircuitSub = AFGCircuitSubsystem::Get(World);

    TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
    Root->SetStringField(TEXT("mode"), TEXT("live_mod"));
    Root->SetStringField(TEXT("net_mode"), bDedicated ? TEXT("dedicated_server") : TEXT("standalone"));
    Root->SetStringField(TEXT("creature_hostility"), TEXT("passive"));
    Root->SetNumberField(TEXT("game_time_seconds"), World->GetTimeSeconds());

    // 1. AI Pioneer / Virtual Agent State
    TSharedPtr<FJsonObject> PioneerObj = MakeShared<FJsonObject>();
    PioneerObj->SetObjectField(TEXT("position"), MakeVectorJson(AILoc));
    PioneerObj->SetObjectField(TEXT("inventory"), SerializeInventory(Inventory));
    PioneerObj->SetBoolField(TEXT("visible_character"), Cast<AFGCharacterPlayer>(GetAIOwnerActor(World)) != nullptr);
    Root->SetObjectField(TEXT("pioneer"), PioneerObj);

    // 1b. Connected Human Observers (read-only metadata)
    TArray<TSharedPtr<FJsonValue>> ObserversArr;
    for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
    {
        APlayerController* PC = It->Get();
        if (!PC)
        {
            continue;
        }
        TSharedPtr<FJsonObject> ObsObj = MakeShared<FJsonObject>();
        const FString Name = PC->PlayerState ? PC->PlayerState->GetPlayerName() : PC->GetName();
        ObsObj->SetStringField(TEXT("name"), Name);
        const FVector ObsLoc = PC->GetPawn() ? PC->GetPawn()->GetActorLocation() : FVector::ZeroVector;
        ObsObj->SetObjectField(TEXT("position"), MakeVectorJson(ObsLoc));
        ObserversArr.Add(MakeShared<FJsonValueObject>(ObsObj));
    }
    Root->SetArrayField(TEXT("observers"), ObserversArr);

    // 2. Progression
    TSharedPtr<FJsonObject> ProgObj = MakeShared<FJsonObject>();
    int32 HighestTier = 0;
    TArray<TSharedPtr<FJsonValue>> CompletedArr;
    TArray<TSharedPtr<FJsonValue>> AvailableArr;
    TSharedPtr<FJsonObject> ActiveCostsObj = MakeShared<FJsonObject>();
    TSharedPtr<FJsonObject> ActivePaidObj = MakeShared<FJsonObject>();
    FString ActiveName;

    if (SchematicMgr)
    {
        HighestTier = SchematicMgr->GetHighestAvailableTechTier();

        if (TSubclassOf<UFGSchematic> Active = SchematicMgr->GetActiveSchematic())
        {
            ActiveName = SchematicShortName(Active);
            const TArray<FItemAmount> Costs = UFGSchematic::GetCost(Active);
            for (const FItemAmount& Cost : Costs)
            {
                ActiveCostsObj->SetNumberField(ItemShortName(Cost.ItemClass), Cost.Amount);
            }
            const TArray<FItemAmount> Paid = SchematicMgr->GetPaidOffCostFor(Active);
            for (const FItemAmount& Item : Paid)
            {
                ActivePaidObj->SetNumberField(ItemShortName(Item.ItemClass), Item.Amount);
            }
        }

        TArray<TSubclassOf<UFGSchematic>> Purchased;
        SchematicMgr->GetAllPurchasedSchematics(Purchased);
        for (TSubclassOf<UFGSchematic> S : Purchased)
        {
            if (S && UFGSchematic::GetType(S) == ESchematicType::EST_Milestone)
            {
                CompletedArr.Add(MakeShared<FJsonValueString>(SchematicShortName(S)));
            }
        }

        TArray<TSubclassOf<UFGSchematic>> Available;
        SchematicMgr->GetAvailableSchematicsOfTypes({ ESchematicType::EST_Milestone }, Available);
        for (TSubclassOf<UFGSchematic> S : Available)
        {
            if (!S || UFGSchematic::GetType(S) != ESchematicType::EST_Milestone)
            {
                continue;
            }
            TSharedPtr<FJsonObject> MObj = MakeShared<FJsonObject>();
            MObj->SetStringField(TEXT("name"), SchematicShortName(S));
            MObj->SetNumberField(TEXT("tier"), UFGSchematic::GetTechTier(S));
            TSharedPtr<FJsonObject> MCosts = MakeShared<FJsonObject>();
            for (const FItemAmount& C : UFGSchematic::GetCost(S))
            {
                MCosts->SetNumberField(ItemShortName(C.ItemClass), C.Amount);
            }
            MObj->SetObjectField(TEXT("costs"), MCosts);
            AvailableArr.Add(MakeShared<FJsonValueObject>(MObj));
        }
    }

    TArray<TSharedPtr<FJsonValue>> RecipesArr;
    TArray<TSharedPtr<FJsonValue>> BuildablesArr;
    if (RecipeMgr)
    {
        TArray<TSubclassOf<UFGRecipe>> Recipes;
        RecipeMgr->GetAllAvailableRecipes(Recipes);
        for (TSubclassOf<UFGRecipe> R : Recipes)
        {
            if (!R)
            {
                continue;
            }
            const FString RName = RecipeShortName(R);
            RecipesArr.Add(MakeShared<FJsonValueString>(RName));
            bool bIsBuildable = R->GetName().StartsWith(TEXT("Recipe_Build_")) || RName.Contains(TEXT("Mk"));
            if (!bIsBuildable)
            {
                const TArray<FItemAmount> Products = UFGRecipe::GetProducts(R);
                for (const FItemAmount& P : Products)
                {
                    if (P.ItemClass && P.ItemClass->IsChildOf(UFGBuildingDescriptor::StaticClass()))
                    {
                        bIsBuildable = true;
                        break;
                    }
                }
            }
            if (bIsBuildable)
            {
                BuildablesArr.Add(MakeShared<FJsonValueString>(RName));
            }
        }
    }

    ProgObj->SetNumberField(TEXT("current_tier"), HighestTier);
    if (ActiveName.IsEmpty())
    {
        ProgObj->SetField(TEXT("active_milestone"), MakeShared<FJsonValueNull>());
    }
    else
    {
        ProgObj->SetStringField(TEXT("active_milestone"), ActiveName);
    }
    ProgObj->SetObjectField(TEXT("active_milestone_costs"), ActiveCostsObj);
    ProgObj->SetObjectField(TEXT("active_milestone_paid"), ActivePaidObj);
    ProgObj->SetArrayField(TEXT("completed_milestones"), CompletedArr);
    ProgObj->SetArrayField(TEXT("available_milestones"), AvailableArr);
    ProgObj->SetArrayField(TEXT("unlocked_recipes"), RecipesArr);
    ProgObj->SetArrayField(TEXT("unlocked_buildables"), BuildablesArr);
    Root->SetObjectField(TEXT("progression"), ProgObj);

    // 3. Power summary across all UFGPowerCircuits
    double TotalCapMW = 0.0;
    double TotalConsMW = 0.0;
    bool bAnyFuseTripped = false;
    if (CircuitSub)
    {
        for (TObjectIterator<UFGPowerCircuit> It; It; ++It)
        {
            UFGPowerCircuit* Circuit = *It;
            if (!Circuit || Circuit->GetWorld() != World)
            {
                continue;
            }
            FPowerCircuitStats Stats;
            Circuit->GetStats(Stats);
            TotalCapMW += Stats.PowerProductionCapacity;
            TotalConsMW += Stats.PowerConsumed;
            bAnyFuseTripped |= Circuit->IsFuseTriggered();
        }
    }
    TSharedPtr<FJsonObject> PowerObj = MakeShared<FJsonObject>();
    PowerObj->SetNumberField(TEXT("capacity_mw"), TotalCapMW);
    PowerObj->SetNumberField(TEXT("consumption_mw"), TotalConsMW);
    PowerObj->SetBoolField(TEXT("fuse_tripped"), bAnyFuseTripped);
    Root->SetObjectField(TEXT("power"), PowerObj);

    // 4. Nearby resource nodes & Resource Well Cores (within 500m of AI anchor)
    constexpr double NodeSearchRadiusCm = 50000.0;
    TArray<TSharedPtr<FJsonValue>> NodesArr;
    for (TActorIterator<AFGResourceNodeBase> It(World); It; ++It)
    {
        AFGResourceNodeBase* NodeBase = *It;
        if (!NodeBase || FVector::Dist(AILoc, NodeBase->GetActorLocation()) > NodeSearchRadiusCm)
        {
            continue;
        }
        TSharedPtr<FJsonObject> NObj = MakeShared<FJsonObject>();
        NObj->SetStringField(TEXT("id"), NodeBase->GetName());
        NObj->SetStringField(TEXT("resource"), ItemShortName(NodeBase->GetResourceClass()));
        if (AFGResourceNode* StdNode = Cast<AFGResourceNode>(NodeBase))
        {
            NObj->SetStringField(TEXT("purity"), PurityToString(StdNode->GetResourcePurity()));
        }
        else
        {
            NObj->SetStringField(TEXT("purity"), TEXT("well_core"));
        }
        NObj->SetObjectField(TEXT("position"), MakeVectorJson(NodeBase->GetActorLocation()));
        NObj->SetBoolField(TEXT("occupied"), NodeBase->IsOccupied());
        NodesArr.Add(MakeShared<FJsonValueObject>(NObj));
    }
    Root->SetArrayField(TEXT("resource_nodes"), NodesArr);

    // 5. Buildings, belts, wires
    TArray<TSharedPtr<FJsonValue>> BuildingsArr;
    TArray<TSharedPtr<FJsonValue>> BeltsArr;
    TArray<TSharedPtr<FJsonValue>> WiresArr;

    for (TActorIterator<AFGBuildable> It(World); It; ++It)
    {
        AFGBuildable* B = *It;
        if (!B)
        {
            continue;
        }

        if (AFGBuildableConveyorBelt* Belt = Cast<AFGBuildableConveyorBelt>(B))
        {
            TSharedPtr<FJsonObject> BeltObj = MakeShared<FJsonObject>();
            BeltObj->SetStringField(TEXT("id"), Belt->GetName());
            UFGFactoryConnectionComponent* Conn0 = Belt->GetConnection0();
            UFGFactoryConnectionComponent* Conn1 = Belt->GetConnection1();
            AActor* FromActor = (Conn0 && Conn0->GetConnection()) ? Conn0->GetConnection()->GetOwner() : nullptr;
            AActor* ToActor = (Conn1 && Conn1->GetConnection()) ? Conn1->GetConnection()->GetOwner() : nullptr;
            BeltObj->SetStringField(TEXT("from_building"), FromActor ? FromActor->GetName() : TEXT(""));
            BeltObj->SetStringField(TEXT("to_building"), ToActor ? ToActor->GetName() : TEXT(""));
            BeltObj->SetNumberField(TEXT("mark"), 1);
            BeltsArr.Add(MakeShared<FJsonValueObject>(BeltObj));
            continue;
        }

        if (AFGBuildableWire* Wire = Cast<AFGBuildableWire>(B))
        {
            TSharedPtr<FJsonObject> WireObj = MakeShared<FJsonObject>();
            WireObj->SetStringField(TEXT("id"), Wire->GetName());
            UFGCircuitConnectionComponent* C0 = Wire->GetConnection(0);
            UFGCircuitConnectionComponent* C1 = Wire->GetConnection(1);
            WireObj->SetStringField(TEXT("from_building"), (C0 && C0->GetOwner()) ? C0->GetOwner()->GetName() : TEXT(""));
            WireObj->SetStringField(TEXT("to_building"), (C1 && C1->GetOwner()) ? C1->GetOwner()->GetName() : TEXT(""));
            WiresArr.Add(MakeShared<FJsonValueObject>(WireObj));
            continue;
        }

        TSharedPtr<FJsonObject> BObj = MakeShared<FJsonObject>();
        BObj->SetStringField(TEXT("id"), B->GetName());
        BObj->SetStringField(TEXT("type"), NormalizeClassName(B->GetClass()));
        BObj->SetObjectField(TEXT("position"), MakeVectorJson(B->GetActorLocation()));
        BObj->SetNumberField(TEXT("yaw"), B->GetActorRotation().Yaw);

        if (AFGBuildableFactory* Factory = Cast<AFGBuildableFactory>(B))
        {
            BObj->SetNumberField(TEXT("clock_speed"), Factory->GetCurrentPotential());
            BObj->SetBoolField(TEXT("powered"), Factory->HasPower());
            BObj->SetBoolField(TEXT("standby"), Factory->IsProductionPaused());
        }
        else
        {
            BObj->SetNumberField(TEXT("clock_speed"), 1.0);
            BObj->SetBoolField(TEXT("powered"), false);
            BObj->SetBoolField(TEXT("standby"), false);
        }

        if (AFGBuildableGeneratorFuel* FuelGen = Cast<AFGBuildableGeneratorFuel>(B))
        {
            BObj->SetField(TEXT("recipe"), MakeShared<FJsonValueNull>());
            BObj->SetObjectField(TEXT("input_buffer"), SerializeInventory(FuelGen->GetFuelInventory()));
            BObj->SetObjectField(TEXT("output_buffer"), MakeShared<FJsonObject>());
        }
        else if (AFGBuildableManufacturer* Manuf = Cast<AFGBuildableManufacturer>(B))
        {
            TSubclassOf<UFGRecipe> CurRec = Manuf->GetCurrentRecipe();
            if (CurRec)
            {
                BObj->SetStringField(TEXT("recipe"), RecipeShortName(CurRec));
            }
            else
            {
                BObj->SetField(TEXT("recipe"), MakeShared<FJsonValueNull>());
            }
            BObj->SetObjectField(TEXT("input_buffer"), SerializeInventory(Manuf->GetInputInventory()));
            BObj->SetObjectField(TEXT("output_buffer"), SerializeInventory(Manuf->GetOutputInventory()));
        }
        else if (AFGBuildableStorage* Storage = Cast<AFGBuildableStorage>(B))
        {
            BObj->SetField(TEXT("recipe"), MakeShared<FJsonValueNull>());
            BObj->SetObjectField(TEXT("input_buffer"), MakeShared<FJsonObject>());
            BObj->SetObjectField(TEXT("output_buffer"), SerializeInventory(Storage->GetStorageInventory()));
        }
        else if (AFGBuildableResourceExtractor* Extractor = Cast<AFGBuildableResourceExtractor>(B))
        {
            BObj->SetField(TEXT("recipe"), MakeShared<FJsonValueNull>());
            BObj->SetObjectField(TEXT("input_buffer"), MakeShared<FJsonObject>());
            BObj->SetObjectField(TEXT("output_buffer"), SerializeInventory(Extractor->GetOutputInventory()));
        }
        else
        {
            BObj->SetField(TEXT("recipe"), MakeShared<FJsonValueNull>());
            BObj->SetObjectField(TEXT("input_buffer"), MakeShared<FJsonObject>());
            BObj->SetObjectField(TEXT("output_buffer"), MakeShared<FJsonObject>());
        }

        BuildingsArr.Add(MakeShared<FJsonValueObject>(BObj));
    }

    Root->SetArrayField(TEXT("buildings"), BuildingsArr);
    Root->SetArrayField(TEXT("belts"), BeltsArr);
    Root->SetArrayField(TEXT("wires"), WiresArr);

    // 5b. Space Elevator / Game Phase progression
    if (AFGGamePhaseManager* PhaseMgr = AFGGamePhaseManager::Get(World))
    {
        TSharedPtr<FJsonObject> ElevObj = MakeShared<FJsonObject>();
        ElevObj->SetNumberField(TEXT("current_phase_index"), PhaseMgr->GetGamePhaseIndexFromGamePhase(PhaseMgr->GetCurrentGamePhase()));
        ElevObj->SetBoolField(TEXT("ready_to_launch"), PhaseMgr->ReadyToGoToNextGamePhase());
        ElevObj->SetBoolField(TEXT("last_phase_reached"), PhaseMgr->IsLastGamePhaseReached());
        TSharedPtr<FJsonObject> RemainingCosts = MakeShared<FJsonObject>();
        for (const FItemAmount& Cost : PhaseMgr->GetTargetGamePhaseCosts())
        {
            if (Cost.ItemClass && Cost.Amount > 0)
            {
                RemainingCosts->SetNumberField(ItemShortName(Cost.ItemClass), Cost.Amount);
            }
        }
        ElevObj->SetObjectField(TEXT("remaining_costs"), RemainingCosts);
        Root->SetObjectField(TEXT("space_elevator"), ElevObj);
    }

    // 5c. Crash Sites / Drop Pods (Hard Drives)
    TArray<TSharedPtr<FJsonValue>> PodArr;
    for (TActorIterator<AFGDropPod> It(World); It; ++It)
    {
        AFGDropPod* Pod = *It;
        if (!IsValid(Pod))
        {
            continue;
        }
        TSharedPtr<FJsonObject> PObj = MakeShared<FJsonObject>();
        PObj->SetStringField(TEXT("id"), Pod->GetName());
        PObj->SetObjectField(TEXT("position"), MakeVectorJson(Pod->GetActorLocation()));
        PObj->SetBoolField(TEXT("has_been_opened"), Pod->HasBeenOpened());
        PObj->SetBoolField(TEXT("has_been_looted"), Pod->HasBeenLooted());
        const FFGDropPodUnlockCost Cost = Pod->GetUnlockCost();
        FString CostTypeStr = TEXT("none");
        if (Cost.CostType == EFGDropPodUnlockCostType::Item)
        {
            CostTypeStr = TEXT("item");
            PObj->SetStringField(TEXT("repair_item"), ItemShortName(Cost.ItemCost.ItemClass));
            PObj->SetNumberField(TEXT("repair_amount"), Cost.ItemCost.Amount);
        }
        else if (Cost.CostType == EFGDropPodUnlockCostType::Power)
        {
            CostTypeStr = TEXT("power");
            PObj->SetNumberField(TEXT("power_required_mw"), Cost.PowerConsumption);
        }
        PObj->SetStringField(TEXT("cost_type"), CostTypeStr);
        bool bPodHasPower = false;
        if (UFGPowerInfoComponent* PInfo = Pod->GetPowerInfo())
        {
            bPodHasPower = PInfo->HasPower();
        }
        PObj->SetBoolField(TEXT("has_power"), bPodHasPower);
        PodArr.Add(MakeShared<FJsonValueObject>(PObj));
    }
    Root->SetArrayField(TEXT("drop_pods"), PodArr);

    // 5d. MAM Research Trees & Hard Drive Library
    if (AFGResearchManager* ResMgr = AFGResearchManager::Get(World))
    {
        AFGSchematicManager* SchMgr = AFGSchematicManager::Get(World);
        TSharedPtr<FJsonObject> MamObj = MakeShared<FJsonObject>();
        MamObj->SetBoolField(TEXT("is_researching"), ResMgr->IsAnyResearchBeingConducted());
        if (TSubclassOf<UFGSchematic> Ongoing = ResMgr->GetResearchBeingConducted())
        {
            MamObj->SetStringField(TEXT("ongoing_schematic"), SchematicShortName(Ongoing));
            MamObj->SetNumberField(TEXT("ongoing_time_left"), ResMgr->GetOngoingResearchTimeLeft(Ongoing));
        }

        TArray<TSharedPtr<FJsonValue>> TreeArr;
        TArray<TSubclassOf<UFGResearchTree>> AllTrees;
        ResMgr->GetAllResearchTrees(AllTrees);
        for (TSubclassOf<UFGResearchTree> Tree : AllTrees)
        {
            if (!Tree)
            {
                continue;
            }
            TSharedPtr<FJsonObject> TObj = MakeShared<FJsonObject>();
            TObj->SetStringField(TEXT("id"), NormalizeClassName(Tree.Get()));
            TObj->SetStringField(TEXT("name"), UFGResearchTree::GetDisplayName(Tree).ToString());
            TObj->SetBoolField(TEXT("unlocked"), ResMgr->IsResesearchTreeUnlocked(Tree));

            TArray<TSharedPtr<FJsonValue>> NodeArr;
            for (UFGResearchTreeNode* Node : UFGResearchTree::GetNodes(Tree))
            {
                if (!IsValid(Node))
                {
                    continue;
                }
                TSubclassOf<UFGSchematic> S = Node->GetNodeSchematic();
                if (!S)
                {
                    continue;
                }
                TSharedPtr<FJsonObject> NObj = MakeShared<FJsonObject>();
                NObj->SetStringField(TEXT("schematic"), SchematicShortName(S));
                NObj->SetStringField(TEXT("name"), UFGSchematic::GetSchematicDisplayName(S).ToString());
                NObj->SetBoolField(TEXT("purchased"), SchMgr ? SchMgr->IsSchematicPurchased(S) : false);
                NObj->SetBoolField(TEXT("can_initiate"), ResMgr->CanResearchBeInitiated(S));
                TSharedPtr<FJsonObject> CostsObj = MakeShared<FJsonObject>();
                for (const FItemAmount& Cost : UFGSchematic::GetCost(S))
                {
                    if (Cost.ItemClass && Cost.Amount > 0)
                    {
                        CostsObj->SetNumberField(ItemShortName(Cost.ItemClass), Cost.Amount);
                    }
                }
                NObj->SetObjectField(TEXT("costs"), CostsObj);
                NodeArr.Add(MakeShared<FJsonValueObject>(NObj));
            }
            TObj->SetArrayField(TEXT("nodes"), NodeArr);
            TreeArr.Add(MakeShared<FJsonValueObject>(TObj));
        }
        MamObj->SetArrayField(TEXT("trees"), TreeArr);

        TArray<TSharedPtr<FJsonValue>> UnclaimedArr;
        TArray<UFGHardDrive*> Unclaimed;
        ResMgr->GetUnclaimedHardDrives(Unclaimed);
        for (int32 i = 0; i < Unclaimed.Num(); ++i)
        {
            if (!IsValid(Unclaimed[i]))
            {
                continue;
            }
            TSharedPtr<FJsonObject> HObj = MakeShared<FJsonObject>();
            HObj->SetNumberField(TEXT("index"), i);
            TArray<TSharedPtr<FJsonValue>> OptArr;
            TArray<TSubclassOf<UFGSchematic>> Opts;
            Unclaimed[i]->GetSchematics(Opts);
            for (TSubclassOf<UFGSchematic> Opt : Opts)
            {
                if (Opt)
                {
                    OptArr.Add(MakeShared<FJsonValueString>(SchematicShortName(Opt)));
                }
            }
            HObj->SetArrayField(TEXT("schematics"), OptArr);
            UnclaimedArr.Add(MakeShared<FJsonValueObject>(HObj));
        }
        MamObj->SetArrayField(TEXT("unclaimed_hard_drives"), UnclaimedArr);
        Root->SetObjectField(TEXT("mam"), MamObj);
    }

    // 5e. Rare World Pickups (Mercer Spheres, Somersloops, Power Slugs)
    TArray<TSharedPtr<FJsonValue>> PickupArr;
    for (TActorIterator<AFGItemPickup> It(World); It; ++It)
    {
        AFGItemPickup* Pickup = *It;
        if (!IsValid(Pickup) || Pickup->IsPickedUp())
        {
            continue;
        }
        TSubclassOf<UFGItemDescriptor> ItemCls = Pickup->GetPickupItemClass();
        if (!ItemCls)
        {
            continue;
        }
        const FString ItemName = ItemShortName(ItemCls);
        if (!ItemName.Contains(TEXT("WAT1")) && !ItemName.Contains(TEXT("WAT2")) && !ItemName.Contains(TEXT("Crystal")))
        {
            continue;
        }
        TSharedPtr<FJsonObject> PObj = MakeShared<FJsonObject>();
        PObj->SetStringField(TEXT("id"), Pickup->GetName());
        PObj->SetStringField(TEXT("item"), ItemName);
        PObj->SetNumberField(TEXT("amount"), Pickup->GetPickupItems().NumItems);
        PObj->SetObjectField(TEXT("position"), MakeVectorJson(Pickup->GetActorLocation()));
        PickupArr.Add(MakeShared<FJsonValueObject>(PObj));
    }
    Root->SetArrayField(TEXT("world_pickups"), PickupArr);

    // 5f. Trains & Train Stations
    TArray<TSharedPtr<FJsonValue>> TrainsArr;
    TArray<TSharedPtr<FJsonValue>> TrainStationsArr;
    if (AFGRailroadSubsystem* RailSub = AFGRailroadSubsystem::Get(World))
    {
        TArray<AFGTrain*> Trains;
        RailSub->GetAllTrains(Trains);
        for (AFGTrain* T : Trains)
        {
            if (!IsValid(T)) continue;
            TSharedPtr<FJsonObject> TObj = MakeShared<FJsonObject>();
            TObj->SetStringField(TEXT("id"), T->GetName());
            TObj->SetStringField(TEXT("name"), T->GetTrainName().ToString());
            TObj->SetBoolField(TEXT("self_driving"), T->IsSelfDrivingEnabled());
            TArray<TSharedPtr<FJsonValue>> StopsArr;
            if (AFGRailroadTimeTable* TT = T->GetTimeTable())
            {
                TArray<FTimeTableStop> Stops;
                TT->GetStops(Stops);
                for (const FTimeTableStop& Stp : Stops)
                {
                    if (Stp.Station)
                    {
                        StopsArr.Add(MakeShared<FJsonValueString>(Stp.Station->GetStationName().ToString()));
                    }
                }
            }
            TObj->SetArrayField(TEXT("stops"), StopsArr);
            TrainsArr.Add(MakeShared<FJsonValueObject>(TObj));
        }

        TArray<AFGTrainStationIdentifier*> Stations;
        RailSub->GetAllTrainStations(Stations);
        for (AFGTrainStationIdentifier* S : Stations)
        {
            if (!IsValid(S)) continue;
            TSharedPtr<FJsonObject> SObj = MakeShared<FJsonObject>();
            SObj->SetStringField(TEXT("id"), S->GetStation() ? S->GetStation()->GetName() : S->GetName());
            SObj->SetStringField(TEXT("name"), S->GetStationName().ToString());
            if (S->GetStation())
            {
                SObj->SetObjectField(TEXT("position"), MakeVectorJson(S->GetStation()->GetActorLocation()));
            }
            TrainStationsArr.Add(MakeShared<FJsonValueObject>(SObj));
        }
    }
    Root->SetArrayField(TEXT("trains"), TrainsArr);
    Root->SetArrayField(TEXT("train_stations"), TrainStationsArr);

    // 5g. Drone Stations
    TArray<TSharedPtr<FJsonValue>> DroneStationsArr;
    for (TActorIterator<AFGBuildableDroneStation> It(World); It; ++It)
    {
        AFGBuildableDroneStation* DS = *It;
        if (!IsValid(DS)) continue;
        TSharedPtr<FJsonObject> DObj = MakeShared<FJsonObject>();
        DObj->SetStringField(TEXT("id"), DS->GetName());
        DObj->SetObjectField(TEXT("position"), MakeVectorJson(DS->GetActorLocation()));
        if (AFGDroneStationInfo* Info = DS->GetInfo())
        {
            DObj->SetStringField(TEXT("name"), Info->GetBuildingTag_Implementation());
            if (AFGDroneStationInfo* Paired = Info->GetPairedStation())
            {
                DObj->SetStringField(TEXT("paired_station"), Paired->GetBuildingTag_Implementation());
            }
        }
        DroneStationsArr.Add(MakeShared<FJsonValueObject>(DObj));
    }
    Root->SetArrayField(TEXT("drone_stations"), DroneStationsArr);

    // 5h. AWESOME Sink Coupons
    if (AFGResourceSinkSubsystem* SinkSub = AFGResourceSinkSubsystem::Get(World))
    {
        TSharedPtr<FJsonObject> SinkObj = MakeShared<FJsonObject>();
        SinkObj->SetNumberField(TEXT("coupons"), SinkSub->GetNumCoupons());
        SinkObj->SetNumberField(TEXT("points_to_next_coupon"), static_cast<double>(SinkSub->GetNumPointsToNextCoupon(EResourceSinkTrack::RST_Default)));
        Root->SetObjectField(TEXT("sink"), SinkObj);
    }

    // 5i. FICSMAS Seasonal Event (status, falling gifts, opened advent calendar days)
    {
        TSharedPtr<FJsonObject> FicsObj = MakeShared<FJsonObject>();
        bool bFicsmasActive = false;
        TArray<TSharedPtr<FJsonValue>> OpenedDaysArr;
        if (AFGEventSubsystem* EvSub = AFGEventSubsystem::Get(World))
        {
            bFicsmasActive = EvSub->IsEventActive(EEvents::EV_Christmas);
            if (TSubclassOf<UFGCalendarRewards> RewardsCls = EvSub->GetCalendarRewardsClass())
            {
                if (const FCalendarData* CalData = EvSub->GetStoredCalendarData(RewardsCls))
                {
                    for (int32 SlotIdx : CalData->OpenedSlotsInCalendar)
                    {
                        OpenedDaysArr.Add(MakeShared<FJsonValueNumber>(SlotIdx + 1));
                    }
                }
            }
        }
        FicsObj->SetBoolField(TEXT("active"), bFicsmasActive);
        FicsObj->SetArrayField(TEXT("opened_calendar_days"), OpenedDaysArr);

        TArray<TSharedPtr<FJsonValue>> GiftsArr;
        for (TActorIterator<AFGFallingGiftBundle> It(World); It; ++It)
        {
            AFGFallingGiftBundle* Gift = *It;
            if (!IsValid(Gift)) continue;
            TSharedPtr<FJsonObject> GObj = MakeShared<FJsonObject>();
            GObj->SetStringField(TEXT("id"), Gift->GetName());
            GObj->SetObjectField(TEXT("position"), MakeVectorJson(Gift->GetActorLocation()));
            GiftsArr.Add(MakeShared<FJsonValueObject>(GObj));
        }
        FicsObj->SetArrayField(TEXT("gifts"), GiftsArr);
        Root->SetObjectField(TEXT("ficsmas"), FicsObj);
    }

    // 6. Recent in-game chat messages (last 15)
    TArray<TSharedPtr<FJsonValue>> ChatArr;
    if (AFGChatManager* ChatMgr = AFGChatManager::Get(World))
    {
        TArray<FChatMessageStruct> Received;
        ChatMgr->GetReceivedChatMessages(Received);
        const int32 StartIdx = FMath::Max(0, Received.Num() - 15);
        for (int32 i = StartIdx; i < Received.Num(); ++i)
        {
            const FChatMessageStruct& M = Received[i];
            TSharedPtr<FJsonObject> CObj = MakeShared<FJsonObject>();
            CObj->SetStringField(TEXT("sender"), M.MessageSender.ToString());
            CObj->SetStringField(TEXT("text"), M.MessageText.ToString());
            CObj->SetNumberField(TEXT("timestamp"), M.ServerTimeStamp);
            ChatArr.Add(MakeShared<FJsonValueObject>(CObj));
        }
    }
    Root->SetArrayField(TEXT("chat_messages"), ChatArr);
    return { 200, SerializeJson(Root) };
}

// ============================================================================
// POST /mine
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteMine(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    UFGInventoryComponent* Inventory = GetAIInventory(World);
    if (!World || !Inventory)
    {
        return FAIResponse::Error(503, TEXT("World or AI inventory not ready"));
    }

    const FString NodeId = Body->GetStringField(TEXT("node_id"));
    const int32 Amount = FMath::Clamp(static_cast<int32>(Body->GetNumberField(TEXT("amount"))), 1, 100);
    AFGResourceNodeBase* Node = FindResourceNodeById(World, NodeId);
    if (!Node)
    {
        return FAIResponse::Error(400, FString::Printf(TEXT("Unknown resource node: %s"), *NodeId));
    }

    SetAIPosition(World, Node->GetActorLocation() + FVector(0.0, 0.0, 150.0));
    TSubclassOf<UFGItemDescriptor> ResClass = Node->GetResourceClass();
    FInventoryStack Stack(Amount, ResClass);
    Inventory->AddStack(Stack, true);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("item"), ItemShortName(ResClass));
    Data->SetNumberField(TEXT("amount"), Amount);
    return FAIResponse::Ok(FString::Printf(TEXT("Mined %d %s"), Amount, *ItemShortName(ResClass)), Data);
}

// ============================================================================
// POST /craft
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteCraft(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    UFGInventoryComponent* Inventory = GetAIInventory(World);
    if (!World || !Inventory)
    {
        return FAIResponse::Error(503, TEXT("World or AI inventory not ready"));
    }

    const FString RecipeName = Body->GetStringField(TEXT("recipe"));
    const int32 Count = FMath::Clamp(static_cast<int32>(Body->GetNumberField(TEXT("count"))), 1, 200);
    TSubclassOf<UFGRecipe> Recipe = FindUnlockedRecipeByName(World, RecipeName);
    if (!Recipe)
    {
        return FAIResponse::Error(400, FString::Printf(TEXT("Recipe not unlocked or unknown: %s"), *RecipeName));
    }

    TArray<FItemAmount> Ingredients = UFGRecipe::GetIngredients(World, Recipe);
    for (FItemAmount& Ing : Ingredients)
    {
        Ing.Amount *= Count;
    }

    FString Missing;
    if (!HasInventoryItems(Inventory, Ingredients, Missing))
    {
        return FAIResponse::Error(409, Missing);
    }

    RemoveInventoryItems(Inventory, Ingredients);
    TArray<FItemAmount> Products = UFGRecipe::GetProducts(Recipe);
    for (FItemAmount& Prod : Products)
    {
        Prod.Amount *= Count;
    }
    AddInventoryItems(Inventory, Products);

    return FAIResponse::Ok(FString::Printf(TEXT("Crafted %dx %s"), Count, *RecipeShortName(Recipe)));
}

// ============================================================================
// POST /build
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteBuild(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    AActor* Owner = GetAIOwnerActor(World);
    UFGInventoryComponent* Inventory = GetAIInventory(World);
    if (!World || !Owner || !Inventory)
    {
        return FAIResponse::Error(503, TEXT("World or AI owner not ready"));
    }

    const FString BuildableType = Body->GetStringField(TEXT("type"));
    TSubclassOf<UFGRecipe> Recipe = FindBuildableRecipeByType(World, BuildableType);
    if (!Recipe)
    {
        return FAIResponse::Error(409, FString::Printf(TEXT("Buildable recipe not unlocked or unknown: %s"), *BuildableType));
    }

    const TArray<FItemAmount> Cost = UFGRecipe::GetIngredients(World, Recipe);
    FString Missing;
    if (!HasInventoryItems(Inventory, Cost, Missing))
    {
        return FAIResponse::Error(409, Missing);
    }

    FVector Location = ReadVectorJson(Body->GetObjectField(TEXT("position")), GetAIPosition(World) + FVector(400, 0, 0));
    const float Yaw = Body->HasField(TEXT("yaw")) ? static_cast<float>(Body->GetNumberField(TEXT("yaw"))) : 0.0f;
    const bool bSnapToGround = Body->HasField(TEXT("snap_to_ground")) ? Body->GetBoolField(TEXT("snap_to_ground")) : true;
    const bool bWorldGrid = Body->HasField(TEXT("world_grid")) ? Body->GetBoolField(TEXT("world_grid")) : false;

    if (bWorldGrid)
    {
        Location.X = FMath::RoundToDouble(Location.X / 800.0) * 800.0;
        Location.Y = FMath::RoundToDouble(Location.Y / 800.0) * 800.0;
        Location.Z = FMath::RoundToDouble(Location.Z / 100.0) * 100.0;
    }

    AFGResourceNodeBase* TargetNode = nullptr;
    if (Body->HasField(TEXT("node_id")) && !Body->GetStringField(TEXT("node_id")).IsEmpty())
    {
        TargetNode = FindResourceNodeById(World, Body->GetStringField(TEXT("node_id")));
        if (!TargetNode)
        {
            return FAIResponse::Error(400, TEXT("Invalid node_id for extractor build"));
        }
        if (TargetNode->IsOccupied())
        {
            return FAIResponse::Error(409, TEXT("Resource node is already occupied"));
        }
        Location = TargetNode->GetActorLocation();
    }

    // Step our visible AI pioneer clear of the build footprint so it never triggers FGCDEncroachingPlayer
    if (IsAIAgentActor(Owner) && FVector::Dist2D(Owner->GetActorLocation(), Location) < 600.0)
    {
        const FVector StepAside = Location + FVector(-700.0, -700.0, 0.0);
        SetAIPosition(World, StepAside, &Location);
    }

    AFGHologram* Hologram = AFGHologram::SpawnHologramFromRecipe(Recipe, Owner, Location, Cast<APawn>(Owner));
    if (!Hologram)
    {
        return FAIResponse::Error(500, TEXT("Failed to spawn hologram from recipe"));
    }

    FHitResult HitResult;
    HitResult.bBlockingHit = true;
    HitResult.Location = Location;
    HitResult.ImpactPoint = Location;
    HitResult.ImpactNormal = FVector::UpVector;
    HitResult.Normal = FVector::UpVector;

    if (TargetNode)
    {
        HitResult.HitObjectHandle = FActorInstanceHandle(TargetNode);
        HitResult.Component = TargetNode->FindComponentByClass<UPrimitiveComponent>();
    }
    else if (bSnapToGround)
    {
        // Snap ground buildings onto terrain/foundation surface via wide WorldStatic vertical trace
        FHitResult GroundHit;
        FCollisionQueryParams TraceParams(SCENE_QUERY_STAT(AIBuildGroundTrace), false, Owner);
        TraceParams.AddIgnoredActor(Hologram);
        if (World->LineTraceSingleByChannel(
                GroundHit,
                FVector(Location.X, Location.Y, Location.Z + 10000.0),
                FVector(Location.X, Location.Y, Location.Z - 10000.0),
                ECC_WorldStatic,
                TraceParams))
        {
            HitResult = GroundHit;
            Location = GroundHit.ImpactPoint;
            if (bWorldGrid)
            {
                Location.Z = FMath::RoundToDouble(Location.Z / 100.0) * 100.0;
                HitResult.Location = Location;
                HitResult.ImpactPoint = Location;
            }
        }
    }

    Hologram->ResetConstructDisqualifiers();
    // Freshly spawned holograms start hidden; ValidatePlacementAndCost immediately adds
    // UFGCDInvalidAimLocation whenever IsHidden() is true.
    Hologram->SetActorHiddenInGame(false);
    Hologram->PreHologramPlacement(HitResult, true);

    const bool bSnapped = Hologram->TrySnapToActor(HitResult);
    if (!bSnapped)
    {
        Hologram->SetHologramLocationAndRotation(HitResult);
        if (!TargetNode)
        {
            Hologram->SetActorLocationAndRotation(Location, FRotator(0.0f, Yaw, 0.0f));
        }
    }
    Hologram->PostHologramPlacement(HitResult, true);
    Hologram->SetActorHiddenInGame(false);
    for (AFGHologram* Child : Hologram->GetHologramChildren())
    {
        if (Child)
        {
            Child->SetActorHiddenInGame(false);
        }
    }

    if (TargetNode && Cast<AFGResourceExtractorHologram>(Hologram) && !bSnapped)
    {
        Hologram->Destroy();
        return FAIResponse::Error(409, FString::Printf(TEXT("Extractor hologram failed to snap to resource node %s"), *TargetNode->GetName()));
    }

    // Validate placement; if only FGCDInitializing remains on a freshly spawned hologram, allow construction
    Hologram->ValidatePlacementAndCost(Inventory);
    if (!Hologram->CanConstruct())
    {
        TArray<TSubclassOf<UFGConstructDisqualifier>> Disqualifiers;
        Hologram->GetConstructDisqualifiers(Disqualifiers);
        TArray<FString> Reasons;
        for (TSubclassOf<UFGConstructDisqualifier> D : Disqualifiers)
        {
            if (D && !D->GetName().Contains(TEXT("FGCDInitializing")))
            {
                Reasons.Add(D->GetName());
            }
        }
        if (Reasons.Num() > 0)
        {
            Hologram->Destroy();
            const FString ReasonStr = FString::Join(Reasons, TEXT(", "));
            return FAIResponse::Error(409, FString::Printf(TEXT("Cannot construct %s: %s"), *BuildableType, *ReasonStr));
        }
    }

    TArray<AActor*> ConstructedActors;
    FNetConstructionID NetId;
    AActor* Built = Hologram->Construct(ConstructedActors, NetId);
    Hologram->Destroy();

    if (!Built)
    {
        return FAIResponse::Error(409, TEXT("Hologram::Construct failed (check clearance or terrain)"));
    }

    RemoveInventoryItems(Inventory, Cost);
    const FVector BuiltLoc = Built->GetActorLocation();
    SetAIPosition(World, BuiltLoc + FVector(-450.0, -450.0, 0.0), &BuiltLoc);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("id"), Built->GetName());
    Data->SetStringField(TEXT("type"), NormalizeClassName(Built->GetClass()));
    Data->SetObjectField(TEXT("position"), MakeVectorJson(Built->GetActorLocation()));
    return FAIResponse::Ok(FString::Printf(TEXT("Built %s (%s)"), *BuildableType, *Built->GetName()), Data);
}

// ============================================================================
// POST /configure
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteConfigure(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    UFGInventoryComponent* Inventory = GetAIInventory(World);
    if (!World)
    {
        return FAIResponse::Error(503, TEXT("World not ready"));
    }

    const FString BuildingId = Body->GetStringField(TEXT("building_id"));
    AFGBuildable* Building = FindBuildingById(World, BuildingId);
    if (!Building)
    {
        return FAIResponse::Error(400, FString::Printf(TEXT("Unknown building_id: %s"), *BuildingId));
    }

    if (Body->HasField(TEXT("recipe")) && !Body->GetStringField(TEXT("recipe")).IsEmpty())
    {
        AFGBuildableManufacturer* Manuf = Cast<AFGBuildableManufacturer>(Building);
        if (!Manuf)
        {
            return FAIResponse::Error(400, TEXT("Building is not a manufacturer"));
        }
        TSubclassOf<UFGRecipe> Recipe = FindUnlockedRecipeByName(World, Body->GetStringField(TEXT("recipe")));
        if (!Recipe)
        {
            return FAIResponse::Error(400, TEXT("Recipe not unlocked or unknown"));
        }
        Manuf->SetRecipe(Recipe);
    }

    if (Body->HasField(TEXT("power_shards")) && Inventory)
    {
        if (AFGBuildableFactory* Factory = Cast<AFGBuildableFactory>(Building))
        {
            const int32 DesiredShards = FMath::Clamp(static_cast<int32>(Body->GetNumberField(TEXT("power_shards"))), 0, 3);
            if (UFGInventoryComponent* PotInv = Factory->GetPotentialInventory())
            {
                TArray<FInventoryStack> AIStacks;
                Inventory->GetInventoryStacks(AIStacks);
                TSubclassOf<UFGItemDescriptor> ShardClass;
                for (const FInventoryStack& S : AIStacks)
                {
                    if (S.HasItems() && ItemShortName(S.Item.GetItemClass()).Equals(TEXT("CrystalShard"), ESearchCase::IgnoreCase))
                    {
                        ShardClass = S.Item.GetItemClass();
                        break;
                    }
                }
                if (ShardClass)
                {
                    const int32 Already = PotInv->GetNumItems(ShardClass);
                    const int32 NeedAdd = FMath::Max(0, DesiredShards - Already);
                    const int32 ToMove = FMath::Min(NeedAdd, Inventory->GetNumItems(ShardClass));
                    if (ToMove > 0)
                    {
                        FInventoryStack Stack(ToMove, ShardClass);
                        const int32 Added = PotInv->AddStack(Stack, true);
                        if (Added > 0)
                        {
                            Inventory->Remove(ShardClass, Added);
                        }
                    }
                }
            }
        }
    }

    if ((Body->HasField(TEXT("somersloops")) || Body->HasField(TEXT("production_boost"))) && Inventory)
    {
        if (AFGBuildableFactory* Factory = Cast<AFGBuildableFactory>(Building))
        {
            const int32 DesiredSloops = Body->HasField(TEXT("somersloops"))
                ? FMath::Clamp(static_cast<int32>(Body->GetNumberField(TEXT("somersloops"))), 0, 4)
                : 0;
            if (DesiredSloops > 0)
            {
                if (UFGInventoryComponent* PotInv = Factory->GetPotentialInventory())
                {
                    TArray<FInventoryStack> AIStacks;
                    Inventory->GetInventoryStacks(AIStacks);
                    TSubclassOf<UFGItemDescriptor> SloopClass;
                    for (const FInventoryStack& S : AIStacks)
                    {
                        if (S.HasItems() && ItemShortName(S.Item.GetItemClass()).Equals(TEXT("WAT1"), ESearchCase::IgnoreCase))
                        {
                            SloopClass = S.Item.GetItemClass();
                            break;
                        }
                    }
                    if (SloopClass)
                    {
                        const int32 Already = PotInv->GetNumItems(SloopClass);
                        const int32 NeedAdd = FMath::Max(0, DesiredSloops - Already);
                        const int32 ToMove = FMath::Min(NeedAdd, Inventory->GetNumItems(SloopClass));
                        if (ToMove > 0)
                        {
                            FInventoryStack Stack(ToMove, SloopClass);
                            const int32 Added = PotInv->AddStack(Stack, true);
                            if (Added > 0)
                            {
                                Inventory->Remove(SloopClass, Added);
                            }
                        }
                    }
                }
            }
            if (Body->HasField(TEXT("production_boost")))
            {
                const float Boost = FMath::Clamp(static_cast<float>(Body->GetNumberField(TEXT("production_boost"))), 1.0f, 2.0f);
                Factory->SetPendingProductionBoost(Boost);
            }
        }
    }

    if (Body->HasField(TEXT("clock_speed")))
    {
        if (AFGBuildableFactory* Factory = Cast<AFGBuildableFactory>(Building))
        {
            const float Potential = FMath::Clamp(static_cast<float>(Body->GetNumberField(TEXT("clock_speed"))), 0.01f, 2.5f);
            Factory->SetPendingPotential(Potential);
        }
    }

    if (Body->HasField(TEXT("standby")))
    {
        if (AFGBuildableFactory* Factory = Cast<AFGBuildableFactory>(Building))
        {
            Factory->SetIsProductionPaused(Body->GetBoolField(TEXT("standby")));
        }
    }

    if (Body->HasField(TEXT("station_name")))
    {
        if (AFGBuildableRailroadStation* Station = Cast<AFGBuildableRailroadStation>(Building))
        {
            if (AFGTrainStationIdentifier* Ident = Station->GetStationIdentifier())
            {
                Ident->SetStationName(FText::FromString(Body->GetStringField(TEXT("station_name"))));
            }
        }
    }

    if (Body->HasField(TEXT("load_mode")))
    {
        if (AFGBuildableTrainPlatformCargo* Cargo = Cast<AFGBuildableTrainPlatformCargo>(Building))
        {
            Cargo->SetIsInLoadMode(Body->GetBoolField(TEXT("load_mode")));
        }
    }

    if (Body->HasField(TEXT("splitter_rules")))
    {
        if (AFGBuildableSplitterSmart* Smart = Cast<AFGBuildableSplitterSmart>(Building))
        {
            const TSharedPtr<FJsonObject> RulesObj = Body->GetObjectField(TEXT("splitter_rules"));
            if (RulesObj.IsValid())
            {
                auto ResolveFilter = [&](const FString& Name) -> TSubclassOf<UFGItemDescriptor>
                {
                    if (Name.Equals(TEXT("Any"), ESearchCase::IgnoreCase) || Name.Equals(TEXT("Wildcard"), ESearchCase::IgnoreCase))
                        return UFGWildCardDescriptor::StaticClass();
                    if (Name.Equals(TEXT("Overflow"), ESearchCase::IgnoreCase))
                        return UFGOverflowDescriptor::StaticClass();
                    if (Name.Equals(TEXT("None"), ESearchCase::IgnoreCase))
                        return UFGNoneDescriptor::StaticClass();
                    if (Name.Equals(TEXT("AnyUndefined"), ESearchCase::IgnoreCase))
                        return UFGAnyUndefinedDescriptor::StaticClass();
                    // Match unlocked recipe product item class by short name
                    if (AFGRecipeManager* RecMgr = AFGRecipeManager::Get(World))
                    {
                        TArray<TSubclassOf<UFGRecipe>> Recipes;
                        RecMgr->GetAllAvailableRecipes(Recipes);
                        for (TSubclassOf<UFGRecipe> R : Recipes)
                        {
                            for (const FItemAmount& Prod : UFGRecipe::GetProducts(R))
                            {
                                if (Prod.ItemClass && ItemShortName(Prod.ItemClass).Equals(Name, ESearchCase::IgnoreCase))
                                {
                                    return Prod.ItemClass;
                                }
                            }
                        }
                    }
                    return UFGNoneDescriptor::StaticClass();
                };

                TArray<FSplitterSortRule> NewRules;
                const TPair<FString, int32> Outputs[] = {
                    {TEXT("left"), 0}, {TEXT("center"), 1}, {TEXT("right"), 2}
                };
                for (const auto& Out : Outputs)
                {
                    if (RulesObj->HasField(Out.Key))
                    {
                        TSubclassOf<UFGItemDescriptor> Desc = ResolveFilter(RulesObj->GetStringField(Out.Key));
                        NewRules.Add(FSplitterSortRule(Desc, Out.Value));
                    }
                }
                if (NewRules.Num() > 0)
                {
                    Smart->SetSortRules(NewRules);
                }
            }
        }
    }

    if (Body->HasField(TEXT("port_name")) || Body->HasField(TEXT("pair_station")))
    {
        if (AFGBuildableDroneStation* DS = Cast<AFGBuildableDroneStation>(Building))
        {
            if (AFGDroneStationInfo* Info = DS->GetInfo())
            {
                if (Body->HasField(TEXT("port_name")))
                {
                    Info->SetBuildingTag_Implementation(Body->GetStringField(TEXT("port_name")));
                }
                if (Body->HasField(TEXT("pair_station")))
                {
                    const FString TargetKey = Body->GetStringField(TEXT("pair_station"));
                    for (TActorIterator<AFGBuildableDroneStation> It(World); It; ++It)
                    {
                        AFGBuildableDroneStation* Other = *It;
                        if (!IsValid(Other) || Other == DS || !Other->GetInfo()) continue;
                        if (Other->GetName().Equals(TargetKey, ESearchCase::IgnoreCase) ||
                            Other->GetInfo()->GetBuildingTag_Implementation().Equals(TargetKey, ESearchCase::IgnoreCase))
                        {
                            Info->PairStation(Other->GetInfo());
                            break;
                        }
                    }
                }
            }
        }
    }

    if (Body->HasField(TEXT("portal_name")) || Body->HasField(TEXT("link_portal")))
    {
        if (AFGBuildablePortalBase* Portal = Cast<AFGBuildablePortalBase>(Building))
        {
            if (Body->HasField(TEXT("portal_name")))
            {
                Portal->SetPortalName(FText::FromString(Body->GetStringField(TEXT("portal_name"))));
            }
            if (Body->HasField(TEXT("link_portal")))
            {
                if (AFGBuildablePortalBase* Other = Cast<AFGBuildablePortalBase>(FindBuildingById(World, Body->GetStringField(TEXT("link_portal")))))
                {
                    Portal->MakeLinkToPortal(Other);
                }
            }
        }
    }

    // Transfer items from AI inventory into GeneratorFuel, Storage, or Manufacturer input
    if (Body->HasField(TEXT("insert_items")) && Inventory)
    {
        UFGInventoryComponent* TargetInv = nullptr;
        if (AFGBuildableGeneratorFuel* FuelGen = Cast<AFGBuildableGeneratorFuel>(Building))
        {
            TargetInv = FuelGen->GetFuelInventory();
        }
        else if (AFGBuildableStorage* Storage = Cast<AFGBuildableStorage>(Building))
        {
            TargetInv = Storage->GetStorageInventory();
        }
        else if (AFGBuildableManufacturer* Manuf = Cast<AFGBuildableManufacturer>(Building))
        {
            TargetInv = Manuf->GetInputInventory();
        }

        if (!TargetInv)
        {
            return FAIResponse::Error(400, TEXT("Target building has no insertable inventory"));
        }

        const TSharedPtr<FJsonObject> ItemsObj = Body->GetObjectField(TEXT("insert_items"));
        if (ItemsObj.IsValid())
        {
            TArray<FInventoryStack> AIStacks;
            Inventory->GetInventoryStacks(AIStacks);

            for (const auto& Pair : ItemsObj->Values)
            {
                const int32 DesiredQty = static_cast<int32>(Pair.Value->AsNumber());
                if (DesiredQty <= 0)
                {
                    continue;
                }
                TSubclassOf<UFGItemDescriptor> MatchedClass;
                for (const FInventoryStack& S : AIStacks)
                {
                    if (S.HasItems() && ItemShortName(S.Item.GetItemClass()).Equals(Pair.Key, ESearchCase::IgnoreCase))
                    {
                        MatchedClass = S.Item.GetItemClass();
                        break;
                    }
                }
                if (!MatchedClass)
                {
                    return FAIResponse::Error(409, FString::Printf(TEXT("Item not in AI inventory: %s"), *Pair.Key));
                }
                const int32 Available = Inventory->GetNumItems(MatchedClass);
                const int32 ToInsert = FMath::Min(DesiredQty, Available);
                if (ToInsert > 0)
                {
                    FInventoryStack Stack(ToInsert, MatchedClass);
                    const int32 Added = TargetInv->AddStack(Stack, true);
                    if (Added > 0)
                    {
                        Inventory->Remove(MatchedClass, Added);
                    }
                }
            }
        }
    }

    if (Body->HasField(TEXT("collect_output")) && Body->GetBoolField(TEXT("collect_output")) && Inventory)
    {
        UFGInventoryComponent* OutInv = nullptr;
        if (AFGBuildableManufacturer* Manuf = Cast<AFGBuildableManufacturer>(Building))
        {
            OutInv = Manuf->GetOutputInventory();
        }
        else if (AFGBuildableResourceExtractor* Ext = Cast<AFGBuildableResourceExtractor>(Building))
        {
            OutInv = Ext->GetOutputInventory();
        }
        else if (AFGBuildableStorage* Storage = Cast<AFGBuildableStorage>(Building))
        {
            OutInv = Storage->GetStorageInventory();
        }

        if (OutInv)
        {
            TArray<FInventoryStack> Stacks;
            OutInv->GetInventoryStacks(Stacks);
            for (FInventoryStack& Stack : Stacks)
            {
                if (Stack.HasItems())
                {
                    const int32 Added = Inventory->AddStack(Stack, true);
                    if (Added > 0)
                    {
                        OutInv->Remove(Stack.Item.GetItemClass(), Added);
                    }
                }
            }
        }
    }

    return FAIResponse::Ok(FString::Printf(TEXT("Configured %s"), *BuildingId));
}

// ============================================================================
// POST /connect/belt
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteConnectBelt(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    AActor* Owner = GetAIOwnerActor(World);
    if (!World || !Owner)
    {
        return FAIResponse::Error(503, TEXT("World or AI owner not ready"));
    }

    const FString FromId = Body->GetStringField(TEXT("from_building"));
    const FString ToId = Body->GetStringField(TEXT("to_building"));
    AActor* From = FindBuildingById(World, FromId);
    AActor* To = FindBuildingById(World, ToId);
    if (!From || !To)
    {
        for (TActorIterator<AFGDropPod> It(World); It; ++It)
        {
            if (IsValid(*It))
            {
                if (!From && It->GetName().Equals(FromId, ESearchCase::IgnoreCase)) From = *It;
                if (!To && It->GetName().Equals(ToId, ESearchCase::IgnoreCase)) To = *It;
            }
        }
    }
    if (!From || !To || From == To)
    {
        return FAIResponse::Error(400, TEXT("Invalid from_building or to_building"));
    }

    UFGFactoryConnectionComponent* OutConn = nullptr;
    TArray<UFGFactoryConnectionComponent*> FromConns;
    From->GetComponents<UFGFactoryConnectionComponent>(FromConns);
    for (UFGFactoryConnectionComponent* C : FromConns)
    {
        if (C && !C->IsConnected() && C->GetDirection() == EFactoryConnectionDirection::FCD_OUTPUT)
        {
            OutConn = C;
            break;
        }
    }

    UFGFactoryConnectionComponent* InConn = nullptr;
    TArray<UFGFactoryConnectionComponent*> ToConns;
    To->GetComponents<UFGFactoryConnectionComponent>(ToConns);
    for (UFGFactoryConnectionComponent* C : ToConns)
    {
        if (C && !C->IsConnected() && C->GetDirection() == EFactoryConnectionDirection::FCD_INPUT)
        {
            InConn = C;
            break;
        }
    }

    if (!OutConn || !InConn)
    {
        return FAIResponse::Error(409, TEXT("No free output/input conveyor ports found on target buildings"));
    }

    const int32 Mark = Body->HasField(TEXT("mark")) ? static_cast<int32>(Body->GetNumberField(TEXT("mark"))) : 1;
    TSubclassOf<UFGRecipe> BeltRecipe = FindBuildableRecipeByType(World, FString::Printf(TEXT("ConveyorBeltMk%d"), Mark));
    if (!BeltRecipe)
    {
        return FAIResponse::Error(409, TEXT("Conveyor belt recipe not unlocked"));
    }

    AFGConveyorBeltHologram* BeltHolo = Cast<AFGConveyorBeltHologram>(
        AFGHologram::SpawnHologramFromRecipe(BeltRecipe, Owner, OutConn->GetComponentLocation(), Cast<APawn>(Owner)));
    if (!BeltHolo)
    {
        return FAIResponse::Error(500, TEXT("Failed to spawn conveyor belt hologram"));
    }

    BeltHolo->ResetConstructDisqualifiers();
    BeltHolo->SetActorHiddenInGame(false);

    FHitResult StartHit;
    StartHit.bBlockingHit = true;
    StartHit.Location = OutConn->GetComponentLocation();
    StartHit.ImpactPoint = OutConn->GetComponentLocation();
    StartHit.ImpactNormal = FVector::UpVector;
    StartHit.Normal = FVector::UpVector;
    StartHit.Component = From->FindComponentByClass<UPrimitiveComponent>();
    StartHit.HitObjectHandle = FActorInstanceHandle(From);
    BeltHolo->PreHologramPlacement(StartHit, true);
    if (!BeltHolo->TrySnapToActor(StartHit))
    {
        BeltHolo->SetHologramLocationAndRotation(StartHit);
    }
    BeltHolo->PostHologramPlacement(StartHit, true);
    BeltHolo->DoMultiStepPlacement(false);

    FHitResult EndHit;
    EndHit.bBlockingHit = true;
    EndHit.Location = InConn->GetComponentLocation();
    EndHit.ImpactPoint = InConn->GetComponentLocation();
    EndHit.ImpactNormal = FVector::UpVector;
    EndHit.Normal = FVector::UpVector;
    EndHit.Component = To->FindComponentByClass<UPrimitiveComponent>();
    EndHit.HitObjectHandle = FActorInstanceHandle(To);
    BeltHolo->PreHologramPlacement(EndHit, true);
    if (!BeltHolo->TrySnapToActor(EndHit))
    {
        BeltHolo->SetHologramLocationAndRotation(EndHit);
    }
    BeltHolo->PostHologramPlacement(EndHit, true);
    BeltHolo->SetActorHiddenInGame(false);
    BeltHolo->ValidatePlacementAndCost(GetAIInventory(World));
    if (!BeltHolo->CanConstruct())
    {
        TArray<TSubclassOf<UFGConstructDisqualifier>> Disqualifiers;
        BeltHolo->GetConstructDisqualifiers(Disqualifiers);
        TArray<FString> Reasons;
        for (TSubclassOf<UFGConstructDisqualifier> D : Disqualifiers)
        {
            if (D && !D->GetName().Contains(TEXT("FGCDInitializing")))
            {
                Reasons.Add(D->GetName());
            }
        }
        if (Reasons.Num() > 0)
        {
            BeltHolo->Destroy();
            return FAIResponse::Error(409, FString::Printf(TEXT("Belt placement invalid: %s"), *FString::Join(Reasons, TEXT(", "))));
        }
    }

    TArray<AActor*> Constructed;
    FNetConstructionID NetId;
    AActor* BuiltBelt = BeltHolo->Construct(Constructed, NetId);
    BeltHolo->Destroy();

    if (!BuiltBelt)
    {
        return FAIResponse::Error(409, TEXT("Belt construction failed (distance/angle/clearance invalid)"));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("id"), BuiltBelt->GetName());
    return FAIResponse::Ok(FString::Printf(TEXT("Connected belt %s -> %s"), *From->GetName(), *To->GetName()), Data);
}

// ============================================================================
// POST /connect/wire
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteConnectWire(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    AActor* Owner = GetAIOwnerActor(World);
    if (!World || !Owner)
    {
        return FAIResponse::Error(503, TEXT("World or AI owner not ready"));
    }

    const FString FromId = Body->GetStringField(TEXT("from_building"));
    const FString ToId = Body->GetStringField(TEXT("to_building"));
    AActor* From = FindBuildingById(World, FromId);
    AActor* To = FindBuildingById(World, ToId);
    if (!From || !To)
    {
        for (TActorIterator<AFGDropPod> It(World); It; ++It)
        {
            if (IsValid(*It))
            {
                if (!From && It->GetName().Equals(FromId, ESearchCase::IgnoreCase)) From = *It;
                if (!To && It->GetName().Equals(ToId, ESearchCase::IgnoreCase)) To = *It;
            }
        }
    }
    if (!From || !To || From == To)
    {
        return FAIResponse::Error(400, TEXT("Invalid from_building or to_building"));
    }

    UFGPowerConnectionComponent* ConnA = From->FindComponentByClass<UFGPowerConnectionComponent>();
    UFGPowerConnectionComponent* ConnB = To->FindComponentByClass<UFGPowerConnectionComponent>();
    if (!ConnA || !ConnB)
    {
        return FAIResponse::Error(409, TEXT("One or both buildings lack a power connection component"));
    }

    TSubclassOf<UFGRecipe> WireRecipe = FindBuildableRecipeByType(World, TEXT("PowerLine"));
    if (!WireRecipe)
    {
        return FAIResponse::Error(409, TEXT("PowerLine recipe not unlocked"));
    }

    AFGWireHologram* WireHolo = Cast<AFGWireHologram>(
        AFGHologram::SpawnHologramFromRecipe(WireRecipe, Owner, ConnA->GetComponentLocation(), Cast<APawn>(Owner)));
    if (!WireHolo)
    {
        return FAIResponse::Error(500, TEXT("Failed to spawn wire hologram"));
    }

    WireHolo->ResetConstructDisqualifiers();
    WireHolo->SetActorHiddenInGame(false);

    FHitResult StartHit;
    StartHit.bBlockingHit = true;
    StartHit.Location = ConnA->GetComponentLocation();
    StartHit.ImpactPoint = ConnA->GetComponentLocation();
    StartHit.ImpactNormal = FVector::UpVector;
    StartHit.Normal = FVector::UpVector;
    StartHit.Component = From->FindComponentByClass<UPrimitiveComponent>();
    StartHit.HitObjectHandle = FActorInstanceHandle(From);
    WireHolo->PreHologramPlacement(StartHit, true);
    if (!WireHolo->TrySnapToActor(StartHit))
    {
        WireHolo->SetHologramLocationAndRotation(StartHit);
    }
    WireHolo->PostHologramPlacement(StartHit, true);
    WireHolo->DoMultiStepPlacement(false);

    FHitResult EndHit;
    EndHit.bBlockingHit = true;
    EndHit.Location = ConnB->GetComponentLocation();
    EndHit.ImpactPoint = ConnB->GetComponentLocation();
    EndHit.ImpactNormal = FVector::UpVector;
    EndHit.Normal = FVector::UpVector;
    EndHit.Component = To->FindComponentByClass<UPrimitiveComponent>();
    EndHit.HitObjectHandle = FActorInstanceHandle(To);
    WireHolo->PreHologramPlacement(EndHit, true);
    if (!WireHolo->TrySnapToActor(EndHit))
    {
        WireHolo->SetHologramLocationAndRotation(EndHit);
    }
    WireHolo->PostHologramPlacement(EndHit, true);
    WireHolo->SetActorHiddenInGame(false);
    WireHolo->ValidatePlacementAndCost(GetAIInventory(World));
    if (!WireHolo->CanConstruct())
    {
        TArray<TSubclassOf<UFGConstructDisqualifier>> Disqualifiers;
        WireHolo->GetConstructDisqualifiers(Disqualifiers);
        TArray<FString> Reasons;
        for (TSubclassOf<UFGConstructDisqualifier> D : Disqualifiers)
        {
            if (D && !D->GetName().Contains(TEXT("FGCDInitializing")))
            {
                Reasons.Add(D->GetName());
            }
        }
        if (Reasons.Num() > 0)
        {
            WireHolo->Destroy();
            return FAIResponse::Error(409, FString::Printf(TEXT("Wire placement invalid: %s"), *FString::Join(Reasons, TEXT(", "))));
        }
    }

    TArray<AActor*> Constructed;
    FNetConstructionID NetId;
    AActor* BuiltWire = WireHolo->Construct(Constructed, NetId);
    WireHolo->Destroy();

    if (!BuiltWire)
    {
        return FAIResponse::Error(409, TEXT("Wire construction failed (too far or max connections reached)"));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("id"), BuiltWire->GetName());
    return FAIResponse::Ok(FString::Printf(TEXT("Connected wire %s <-> %s"), *From->GetName(), *To->GetName()), Data);
}

// ============================================================================
// POST /milestone/select | /pay | /launch
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteMilestoneSelect(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    AFGSchematicManager* SchematicMgr = AFGSchematicManager::Get(World);
    if (!World || !SchematicMgr)
    {
        return FAIResponse::Error(503, TEXT("SchematicManager not ready"));
    }

    const FString Name = Body->GetStringField(TEXT("name"));
    TSubclassOf<UFGSchematic> Schematic = FindAvailableSchematicByName(World, Name);
    if (!Schematic)
    {
        return FAIResponse::Error(400, FString::Printf(TEXT("Milestone not available: %s"), *Name));
    }

    SchematicMgr->SetActiveSchematic(Schematic);
    return FAIResponse::Ok(FString::Printf(TEXT("Selected milestone %s"), *SchematicShortName(Schematic)));
}

FAIResponse FAIWorldBridge::ExecuteMilestonePay(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    UFGInventoryComponent* Inventory = GetAIInventory(World);
    AFGSchematicManager* SchematicMgr = AFGSchematicManager::Get(World);
    if (!World || !Inventory || !SchematicMgr)
    {
        return FAIResponse::Error(503, TEXT("SchematicManager or AI inventory not ready"));
    }

    TSubclassOf<UFGSchematic> Active = SchematicMgr->GetActiveSchematic();
    if (!Active)
    {
        return FAIResponse::Error(409, TEXT("No active milestone selected"));
    }

    const TSharedPtr<FJsonObject>* ItemsObj = nullptr;
    if (!Body->TryGetObjectField(TEXT("items"), ItemsObj) || !ItemsObj)
    {
        return FAIResponse::Error(400, TEXT("Missing items object"));
    }

    TArray<FItemAmount> ToPay;
    for (const FItemAmount& Cost : UFGSchematic::GetCost(Active))
    {
        const FString Key = ItemShortName(Cost.ItemClass);
        if ((*ItemsObj)->HasField(Key))
        {
            const int32 Requested = static_cast<int32>((*ItemsObj)->GetNumberField(Key));
            const int32 Have = Inventory->GetNumItems(Cost.ItemClass);
            const int32 PayAmt = FMath::Min(Requested, Have);
            if (PayAmt > 0)
            {
                ToPay.Add(FItemAmount(Cost.ItemClass, PayAmt));
            }
        }
    }

    if (ToPay.Num() == 0)
    {
        return FAIResponse::Error(409, TEXT("No matching milestone items available in AI inventory"));
    }

    RemoveInventoryItems(Inventory, ToPay);
    SchematicMgr->PayOffOnSchematic(Active, ToPay);
    return FAIResponse::Ok(FString::Printf(TEXT("Deposited items into %s"), *SchematicShortName(Active)));
}

FAIResponse FAIWorldBridge::ExecuteMilestoneLaunch()
{
    UWorld* World = GetGameWorld();
    AFGSchematicManager* SchematicMgr = AFGSchematicManager::Get(World);
    if (!World || !SchematicMgr)
    {
        return FAIResponse::Error(503, TEXT("SchematicManager not ready"));
    }

    TSubclassOf<UFGSchematic> Active = SchematicMgr->GetActiveSchematic();
    if (!Active)
    {
        return FAIResponse::Error(409, TEXT("No active milestone selected"));
    }

    if (!SchematicMgr->IsSchematicPaidOff(Active))
    {
        return FAIResponse::Error(409, TEXT("Active milestone is not fully paid off yet"));
    }

    const FString Name = SchematicShortName(Active);
    SchematicMgr->LaunchShip(GetPrimaryPioneer(World));
    return FAIResponse::Ok(FString::Printf(TEXT("Launched milestone: %s"), *Name));
}

// ============================================================================
// POST /wait & POST /camera
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteWait(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    const double Secs = Body->HasField(TEXT("seconds")) ? Body->GetNumberField(TEXT("seconds")) : 5.0;
    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetNumberField(TEXT("game_time_seconds"), World ? World->GetTimeSeconds() : 0.0);
    Data->SetNumberField(TEXT("recommended_sleep_seconds"), Secs);
    return FAIResponse::Ok(TEXT("Live game runs in real time"), Data);
}

FAIResponse FAIWorldBridge::ExecuteCamera(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    if (!World)
    {
        return FAIResponse::Error(503, TEXT("World not ready"));
    }

    const FVector Target = ReadVectorJson(Body->GetObjectField(TEXT("target")), GetAIPosition(World));
    const float Yaw = Body->HasField(TEXT("yaw")) ? static_cast<float>(Body->GetNumberField(TEXT("yaw"))) : 0.0f;
    const float Pitch = Body->HasField(TEXT("pitch")) ? static_cast<float>(Body->GetNumberField(TEXT("pitch"))) : -20.0f;

    // On a Dedicated Server, never hijack human observers' cameras unless observer_name explicitly opts in
    if (IsDedicatedServer(World))
    {
        const FString ObserverName = Body->HasField(TEXT("observer_name")) ? Body->GetStringField(TEXT("observer_name")) : TEXT("");
        if (!ObserverName.IsEmpty())
        {
            for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
            {
                APlayerController* PC = It->Get();
                if (!PC || !PC->PlayerState || !PC->PlayerState->GetPlayerName().Equals(ObserverName, ESearchCase::IgnoreCase))
                {
                    continue;
                }
                if (APawn* Pawn = PC->GetPawn())
                {
                    Pawn->SetActorLocation(Target + FVector(-400.0, 0.0, 300.0));
                }
                PC->SetControlRotation(FRotator(Pitch, Yaw, 0.0f));
                return FAIResponse::Ok(FString::Printf(TEXT("Moved opted-in director cam '%s'"), *ObserverName));
            }
        }
        SetAIPosition(World, Target);
        return FAIResponse::Ok(TEXT("Dedicated server mode: updated AI anchor; observer cameras untouched"));
    }

    APlayerController* PC = World->GetFirstPlayerController();
    AFGCharacterPlayer* Pioneer = GetPrimaryPioneer(World);
    if (!PC || !Pioneer)
    {
        return FAIResponse::Error(503, TEXT("PlayerController or Pioneer not ready"));
    }

    Pioneer->SetActorLocation(Target + FVector(-400.0, 0.0, 300.0));
    PC->SetControlRotation(FRotator(Pitch, Yaw, 0.0f));
    return FAIResponse::Ok(TEXT("Updated spectator camera"));
}

// ============================================================================
// POST /chat
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteChat(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    AFGChatManager* ChatMgr = World ? AFGChatManager::Get(World) : nullptr;
    if (!World || !ChatMgr)
    {
        return FAIResponse::Error(503, TEXT("ChatManager not ready"));
    }

    const FString Message = Body->HasField(TEXT("message")) ? Body->GetStringField(TEXT("message")) : TEXT("");
    if (Message.IsEmpty())
    {
        return FAIResponse::Error(400, TEXT("Missing non-empty 'message' field"));
    }

    const FString Sender = (Body->HasField(TEXT("sender")) && !Body->GetStringField(TEXT("sender")).IsEmpty())
        ? Body->GetStringField(TEXT("sender"))
        : TEXT("AI");

    FChatMessageStruct ChatMsg;
    ChatMsg.MessageType = EFGChatMessageType::CMT_PlayerMessage;
    ChatMsg.MessageSender = FText::FromString(Sender);
    ChatMsg.MessageSenderColor = FLinearColor(0.98f, 0.58f, 0.28f, 1.0f);
    ChatMsg.MessageText = FText::FromString(Message);

    ChatMgr->BroadcastChatMessage(ChatMsg, nullptr);
    return FAIResponse::Ok(FString::Printf(TEXT("Sent chat message as %s"), *Sender));
}


// ============================================================================
// POST /gather (foliage leaves/wood + clearing resource deposit boulders)
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteGather(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    UFGInventoryComponent* Inventory = GetAIInventory(World);
    if (!World || !Inventory)
    {
        return FAIResponse::Error(503, TEXT("World or AI inventory not ready"));
    }

    const FVector Center = Body->HasField(TEXT("position"))
        ? ReadVectorJson(Body->GetObjectField(TEXT("position")), GetAIPosition(World))
        : GetAIPosition(World);
    const float Radius = FMath::Clamp(
        Body->HasField(TEXT("radius")) ? static_cast<float>(Body->GetNumberField(TEXT("radius"))) : 1500.0f,
        100.0f, 5000.0f);
    const int32 MaxCount = FMath::Clamp(
        Body->HasField(TEXT("max_count")) ? static_cast<int32>(Body->GetNumberField(TEXT("max_count"))) : 25,
        1, 100);
    const bool bClearDeposits = Body->HasField(TEXT("clear_deposits")) ? Body->GetBoolField(TEXT("clear_deposits")) : true;
    const bool bSkipFoliage = Body->HasField(TEXT("skip_foliage")) && Body->GetBoolField(TEXT("skip_foliage"));
    const bool bCollectPickups = Body->HasField(TEXT("collect_pickups")) ? Body->GetBoolField(TEXT("collect_pickups")) : true;
    const FString PickupIdFilter = Body->HasField(TEXT("pickup_id")) ? Body->GetStringField(TEXT("pickup_id")) : TEXT("");
    TArray<FString> ItemFilters;
    if (Body->HasField(TEXT("item_filter")))
    {
        for (const TSharedPtr<FJsonValue>& Val : Body->GetArrayField(TEXT("item_filter")))
        {
            if (Val.IsValid()) ItemFilters.Add(Val->AsString());
        }
    }

    SetAIPosition(World, Center);

    TMap<FString, int32> GatheredTotals;
    int32 FoliageRemoved = 0;
    int32 DepositsCleared = 0;
    int32 PickupsCollected = 0;

    // 1. Harvest real foliage instances via AFGFoliageRemovalSubsystem
    if (!bSkipFoliage)
    if (AFGFoliageRemovalSubsystem* FoliageSub = AFGFoliageRemovalSubsystem::Get(World))
    {
        TMap<UHierarchicalInstancedStaticMeshComponent*, TArray<int32>> Found;
        FoliageSub->GetFoliageWithinRadius(Center, Radius, Found);

        for (auto& Pair : Found)
        {
            if (FoliageRemoved >= MaxCount)
            {
                break;
            }
            UHierarchicalInstancedStaticMeshComponent* Hism = Pair.Key;
            if (!Hism)
            {
                continue;
            }
            UStaticMesh* Mesh = Hism->GetStaticMesh();
            UFGFoliageResourceUserData* UserData = Mesh ? Mesh->GetAssetUserData<UFGFoliageResourceUserData>() : nullptr;
            if (!UserData)
            {
                continue;
            }

            // Remove in descending index order so instance IDs remain valid during removal
            TArray<int32>& Indices = Pair.Value;
            Indices.Sort([](int32 A, int32 B) { return A > B; });

            const TArray<FItemDropWithChance>& Drops = UserData->GetPickupItems();
            for (int32 InstIdx : Indices)
            {
                if (FoliageRemoved >= MaxCount)
                {
                    break;
                }
                if (FoliageSub->RemoveFoliageInstance(Hism, InstIdx))
                {
                    ++FoliageRemoved;
                    for (const FItemDropWithChance& DropWithChance : Drops)
                    {
                        if (!DropWithChance.Drop.ItemClass)
                        {
                            continue;
                        }
                        if (DropWithChance.DropChance >= 1.0f || FMath::FRand() <= DropWithChance.DropChance)
                        {
                            const int32 Qty = FMath::Max(1, FMath::RandRange(
                                DropWithChance.Drop.NumItems.Min,
                                FMath::Max(DropWithChance.Drop.NumItems.Min, DropWithChance.Drop.NumItems.Max)));
                            FInventoryStack Stack(Qty, DropWithChance.Drop.ItemClass);
                            const int32 Added = Inventory->AddStack(Stack, true);
                            if (Added > 0)
                            {
                                GatheredTotals.FindOrAdd(ItemShortName(DropWithChance.Drop.ItemClass)) += Added;
                            }
                        }
                    }
                }
            }
        }
    }

    // 2. Clear hand-mineable resource deposit boulders within radius (e.g. boulders blocking resource nodes)
    if (bClearDeposits)
    {
        TArray<AFGResourceDeposit*> DepositsToClear;
        for (TActorIterator<AFGResourceDeposit> It(World); It; ++It)
        {
            AFGResourceDeposit* Dep = *It;
            if (Dep && !Dep->IsDepositEmpty() && FVector::Dist(Center, Dep->GetActorLocation()) <= Radius)
            {
                DepositsToClear.Add(Dep);
            }
        }
        for (AFGResourceDeposit* Dep : DepositsToClear)
        {
            TSubclassOf<UFGItemDescriptor> ResClass = Dep->GetResourceClass();
            if (ResClass)
            {
                FInventoryStack Stack(30, ResClass);
                const int32 Added = Inventory->AddStack(Stack, true);
                if (Added > 0)
                {
                    GatheredTotals.FindOrAdd(ItemShortName(ResClass)) += Added;
                }
            }
            Dep->Destroy();
            ++DepositsCleared;
        }
    }

    // 3. Collect world item pickups (Mercer Spheres, Somersloops, Power Slugs, debris pickups)
    if (bCollectPickups)
    {
        TArray<AFGItemPickup*> PickupsToTake;
        for (TActorIterator<AFGItemPickup> It(World); It; ++It)
        {
            AFGItemPickup* Pickup = *It;
            if (!IsValid(Pickup) || Pickup->IsPickedUp())
            {
                continue;
            }
            if (!PickupIdFilter.IsEmpty())
            {
                if (Pickup->GetName().Equals(PickupIdFilter, ESearchCase::IgnoreCase))
                {
                    PickupsToTake.Add(Pickup);
                    break;
                }
                continue;
            }
            if (FVector::Dist(Center, Pickup->GetActorLocation()) > Radius)
            {
                continue;
            }
            TSubclassOf<UFGItemDescriptor> ItemCls = Pickup->GetPickupItemClass();
            if (!ItemCls)
            {
                continue;
            }
            const FString ItemName = ItemShortName(ItemCls);
            if (ItemFilters.Num() > 0)
            {
                bool bMatched = false;
                for (const FString& F : ItemFilters)
                {
                    if (ItemName.Contains(F))
                    {
                        bMatched = true;
                        break;
                    }
                }
                if (!bMatched) continue;
            }
            PickupsToTake.Add(Pickup);
        }
        for (AFGItemPickup* Pickup : PickupsToTake)
        {
            FInventoryStack Stack = Pickup->GetPickupItems();
            if (!Stack.HasItems() || !Stack.Item.GetItemClass())
            {
                continue;
            }
            const FString ItemName = ItemShortName(Stack.Item.GetItemClass());
            const int32 Added = Inventory->AddStack(Stack, true);
            if (Added > 0)
            {
                GatheredTotals.FindOrAdd(ItemName) += Added;
                Pickup->ClearPickup();
                if (Pickup->GetDestroyOnPickup())
                {
                    Pickup->Destroy();
                }
                ++PickupsCollected;
            }
        }
    }

    // 4. Collect nearby FICSMAS Falling Gift Bundles (AFGFallingGiftBundle)
    const bool bCollectGifts = Body->HasField(TEXT("collect_gifts")) ? Body->GetBoolField(TEXT("collect_gifts")) : true;
    if (bCollectGifts)
    {
        AFGCharacterPlayer* GiftChar = Cast<AFGCharacterPlayer>(GetAIOwnerActor(World));
        if (!GiftChar)
        {
            GiftChar = GetPrimaryPioneer(World);
        }
        TArray<AFGFallingGiftBundle*> GiftsToTake;
        for (TActorIterator<AFGFallingGiftBundle> It(World); It; ++It)
        {
            AFGFallingGiftBundle* Gift = *It;
            if (!IsValid(Gift)) continue;
            if (!PickupIdFilter.IsEmpty())
            {
                if (!Gift->GetName().Equals(PickupIdFilter, ESearchCase::IgnoreCase)) continue;
            }
            else if (FVector::Dist(Center, Gift->GetActorLocation()) > Radius)
            {
                continue;
            }
            GiftsToTake.Add(Gift);
        }
        for (AFGFallingGiftBundle* Gift : GiftsToTake)
        {
            if (GiftChar)
            {
                FUseState UseState;
                Gift->OnUse_Implementation(GiftChar, UseState);
                GatheredTotals.FindOrAdd(TEXT("Gift")) += 1;
                ++PickupsCollected;
            }
        }
    }

    TSharedPtr<FJsonObject> ItemsObj = MakeShared<FJsonObject>();
    for (const auto& Pair : GatheredTotals)
    {
        ItemsObj->SetNumberField(Pair.Key, Pair.Value);
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetNumberField(TEXT("foliage_removed"), FoliageRemoved);
    Data->SetNumberField(TEXT("deposits_cleared"), DepositsCleared);
    Data->SetNumberField(TEXT("pickups_collected"), PickupsCollected);
    Data->SetObjectField(TEXT("gathered"), ItemsObj);
    return FAIResponse::Ok(
        FString::Printf(TEXT("Gathered %d foliage, cleared %d boulders, collected %d pickups"), FoliageRemoved, DepositsCleared, PickupsCollected),
        Data);
}

// ============================================================================
// POST /dismantle
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteDismantle(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    UFGInventoryComponent* Inventory = GetAIInventory(World);
    if (!World || !Inventory)
    {
        return FAIResponse::Error(503, TEXT("World or AI inventory not ready"));
    }

    TArray<FString> TargetIds;
    if (Body->HasField(TEXT("building_id")) && !Body->GetStringField(TEXT("building_id")).IsEmpty())
    {
        TargetIds.Add(Body->GetStringField(TEXT("building_id")));
    }
    if (Body->HasField(TEXT("building_ids")))
    {
        for (const TSharedPtr<FJsonValue>& Val : Body->GetArrayField(TEXT("building_ids")))
        {
            if (Val.IsValid() && !Val->AsString().IsEmpty())
            {
                TargetIds.AddUnique(Val->AsString());
            }
        }
    }

    if (TargetIds.Num() == 0)
    {
        return FAIResponse::Error(400, TEXT("Provide building_id or building_ids to dismantle"));
    }

    TArray<TSharedPtr<FJsonValue>> DismantledArr;
    TArray<TSharedPtr<FJsonValue>> FailedArr;
    TMap<FString, int32> RefundTotals;

    for (const FString& Id : TargetIds)
    {
        AFGBuildable* Building = FindBuildingById(World, Id);
        if (!IsValid(Building) ||
            Building->GetIsLightweightTemporary() ||
            Building->ManagedByLightweightBuildableSubsystem() ||
            !Building->GetClass()->ImplementsInterface(UFGDismantleInterface::StaticClass()) ||
            !IFGDismantleInterface::Execute_CanDismantle(Building))
        {
            FailedArr.Add(MakeShared<FJsonValueString>(Id));
            continue;
        }

        const FVector BPos = Building->GetActorLocation();
        SetAIPosition(World, BPos + FVector(-450.0, -450.0, 0.0), &BPos);

        TArray<FInventoryStack> RefundStacks;
        IFGDismantleInterface::Execute_GetDismantleRefund(Building, RefundStacks, false);
        for (FInventoryStack& Stack : RefundStacks)
        {
            if (Stack.HasItems())
            {
                const int32 Added = Inventory->AddStack(Stack, true);
                if (Added > 0)
                {
                    RefundTotals.FindOrAdd(ItemShortName(Stack.Item.GetItemClass())) += Added;
                }
            }
        }

        IFGDismantleInterface::Execute_Dismantle(Building);
        DismantledArr.Add(MakeShared<FJsonValueString>(Id));
    }

    TSharedPtr<FJsonObject> RefundObj = MakeShared<FJsonObject>();
    for (const auto& Pair : RefundTotals)
    {
        RefundObj->SetNumberField(Pair.Key, Pair.Value);
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetArrayField(TEXT("dismantled"), DismantledArr);
    Data->SetArrayField(TEXT("not_found"), FailedArr);
    Data->SetObjectField(TEXT("refunded"), RefundObj);

    if (DismantledArr.Num() == 0)
    {
        return FAIResponse::Error(404, TEXT("No matching buildables found to dismantle"));
    }
    return FAIResponse::Ok(FString::Printf(TEXT("Dismantled %d buildable(s)"), DismantledArr.Num()), Data);
}

// ============================================================================
// POST /connect/pipe
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteConnectPipe(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    AActor* Owner = GetAIOwnerActor(World);
    if (!World || !Owner)
    {
        return FAIResponse::Error(503, TEXT("World or AI owner not ready"));
    }

    const FString FromId = Body->GetStringField(TEXT("from_building"));
    const FString ToId = Body->GetStringField(TEXT("to_building"));
    AActor* From = FindBuildingById(World, FromId);
    AActor* To = FindBuildingById(World, ToId);
    if (!From || !To)
    {
        for (TActorIterator<AFGDropPod> It(World); It; ++It)
        {
            if (IsValid(*It))
            {
                if (!From && It->GetName().Equals(FromId, ESearchCase::IgnoreCase)) From = *It;
                if (!To && It->GetName().Equals(ToId, ESearchCase::IgnoreCase)) To = *It;
            }
        }
    }
    if (!From || !To || From == To)
    {
        return FAIResponse::Error(400, TEXT("Invalid from_building or to_building"));
    }

    const bool bIsHypertube = Body->HasField(TEXT("hypertube")) && Body->GetBoolField(TEXT("hypertube"));
    FVector StartLoc = FVector::ZeroVector;
    FVector EndLoc = FVector::ZeroVector;

    if (bIsHypertube)
    {
        UFGPipeConnectionComponentHyper* OutHyper = nullptr;
        TArray<UFGPipeConnectionComponentHyper*> FromH;
        From->GetComponents<UFGPipeConnectionComponentHyper>(FromH);
        for (UFGPipeConnectionComponentHyper* C : FromH)
        {
            if (C && !C->IsConnected())
            {
                OutHyper = C;
                break;
            }
        }
        UFGPipeConnectionComponentHyper* InHyper = nullptr;
        TArray<UFGPipeConnectionComponentHyper*> ToH;
        To->GetComponents<UFGPipeConnectionComponentHyper>(ToH);
        for (UFGPipeConnectionComponentHyper* C : ToH)
        {
            if (C && !C->IsConnected())
            {
                InHyper = C;
                break;
            }
        }
        StartLoc = OutHyper ? OutHyper->GetComponentLocation() : (From->GetActorLocation() + FVector(0.0f, 0.0f, 175.0f));
        EndLoc = InHyper ? InHyper->GetComponentLocation() : (To->GetActorLocation() + FVector(0.0f, 0.0f, 175.0f));
    }
    else
    {
        UFGPipeConnectionComponent* OutConn = nullptr;
        TArray<UFGPipeConnectionComponent*> FromConns;
        From->GetComponents<UFGPipeConnectionComponent>(FromConns);
        for (UFGPipeConnectionComponent* C : FromConns)
        {
            if (C && !C->IsConnected() &&
                (C->GetPipeConnectionType() == EPipeConnectionType::PCT_PRODUCER ||
                 C->GetPipeConnectionType() == EPipeConnectionType::PCT_ANY))
            {
                OutConn = C;
                break;
            }
        }

        UFGPipeConnectionComponent* InConn = nullptr;
        TArray<UFGPipeConnectionComponent*> ToConns;
        To->GetComponents<UFGPipeConnectionComponent>(ToConns);
        for (UFGPipeConnectionComponent* C : ToConns)
        {
            if (C && !C->IsConnected() &&
                (C->GetPipeConnectionType() == EPipeConnectionType::PCT_CONSUMER ||
                 C->GetPipeConnectionType() == EPipeConnectionType::PCT_ANY))
            {
                InConn = C;
                break;
            }
        }

        if (!OutConn || !InConn)
        {
            return FAIResponse::Error(409, TEXT("No free producer/consumer pipe ports found on target buildings"));
        }
        StartLoc = OutConn->GetComponentLocation();
        EndLoc = InConn->GetComponentLocation();
    }

    const int32 Mark = Body->HasField(TEXT("mark")) ? static_cast<int32>(Body->GetNumberField(TEXT("mark"))) : 1;
    const FString PipeName = bIsHypertube ? TEXT("PipeHyper") : ((Mark == 2) ? TEXT("PipelineMK2") : TEXT("Pipeline"));
    TSubclassOf<UFGRecipe> PipeRecipe = FindBuildableRecipeByType(World, PipeName);
    if (!PipeRecipe && !bIsHypertube)
    {
        PipeRecipe = FindBuildableRecipeByType(World, FString::Printf(TEXT("PipelineMk%d"), Mark));
    }
    if (!PipeRecipe)
    {
        return FAIResponse::Error(409, FString::Printf(TEXT("Pipeline recipe not unlocked: %s"), *PipeName));
    }

    AFGPipelineHologram* PipeHolo = Cast<AFGPipelineHologram>(
        AFGHologram::SpawnHologramFromRecipe(PipeRecipe, Owner, StartLoc, Cast<APawn>(Owner)));
    if (!PipeHolo)
    {
        return FAIResponse::Error(500, TEXT("Failed to spawn pipeline hologram"));
    }

    PipeHolo->ResetConstructDisqualifiers();
    PipeHolo->SetActorHiddenInGame(false);

    FHitResult StartHit;
    StartHit.bBlockingHit = true;
    StartHit.Location = StartLoc;
    StartHit.ImpactPoint = StartLoc;
    StartHit.ImpactNormal = FVector::UpVector;
    StartHit.Normal = FVector::UpVector;
    StartHit.Component = From->FindComponentByClass<UPrimitiveComponent>();
    StartHit.HitObjectHandle = FActorInstanceHandle(From);
    PipeHolo->PreHologramPlacement(StartHit, true);
    if (!PipeHolo->TrySnapToActor(StartHit))
    {
        PipeHolo->SetHologramLocationAndRotation(StartHit);
    }
    PipeHolo->PostHologramPlacement(StartHit, true);
    PipeHolo->DoMultiStepPlacement(false);

    FHitResult EndHit;
    EndHit.bBlockingHit = true;
    EndHit.Location = EndLoc;
    EndHit.ImpactPoint = EndLoc;
    EndHit.ImpactNormal = FVector::UpVector;
    EndHit.Normal = FVector::UpVector;
    EndHit.Component = To->FindComponentByClass<UPrimitiveComponent>();
    EndHit.HitObjectHandle = FActorInstanceHandle(To);
    PipeHolo->PreHologramPlacement(EndHit, true);
    if (!PipeHolo->TrySnapToActor(EndHit))
    {
        PipeHolo->SetHologramLocationAndRotation(EndHit);
    }
    PipeHolo->PostHologramPlacement(EndHit, true);
    PipeHolo->SetActorHiddenInGame(false);
    PipeHolo->ValidatePlacementAndCost(GetAIInventory(World));

    if (!PipeHolo->CanConstruct())
    {
        TArray<TSubclassOf<UFGConstructDisqualifier>> Disqualifiers;
        PipeHolo->GetConstructDisqualifiers(Disqualifiers);
        TArray<FString> Reasons;
        for (TSubclassOf<UFGConstructDisqualifier> D : Disqualifiers)
        {
            if (D && !D->GetName().Contains(TEXT("FGCDInitializing")))
            {
                Reasons.Add(D->GetName());
            }
        }
        if (Reasons.Num() > 0)
        {
            PipeHolo->Destroy();
            return FAIResponse::Error(409, FString::Printf(TEXT("Pipe placement invalid: %s"), *FString::Join(Reasons, TEXT(", "))));
        }
    }

    TArray<AActor*> Constructed;
    FNetConstructionID NetId;
    AActor* BuiltPipe = PipeHolo->Construct(Constructed, NetId);
    PipeHolo->Destroy();

    if (!BuiltPipe)
    {
        return FAIResponse::Error(409, TEXT("Pipeline construction failed"));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("id"), BuiltPipe->GetName());
    return FAIResponse::Ok(FString::Printf(TEXT("Connected pipe %s -> %s"), *From->GetName(), *To->GetName()), Data);
}

// ============================================================================
// POST /power/reset_fuse
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteResetFuse()
{
    UWorld* World = GetGameWorld();
    if (!World)
    {
        return FAIResponse::Error(503, TEXT("World not ready"));
    }

    TArray<UFGPowerCircuit*> TrippedCircuits;
    for (TObjectIterator<UFGPowerCircuit> It; It; ++It)
    {
        UFGPowerCircuit* Circuit = *It;
        if (IsValid(Circuit) &&
            !Circuit->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) &&
            Circuit->GetWorld() == World &&
            Circuit->GetCircuitID() != INDEX_NONE &&
            Circuit->GetCircuitGroupID() != INDEX_NONE &&
            Circuit->GetComponents().Num() > 0 &&
            Circuit->IsFuseTriggered())
        {
            TrippedCircuits.Add(Circuit);
        }
    }

    int32 ResetCount = 0;
    for (UFGPowerCircuit* Circuit : TrippedCircuits)
    {
        if (IsValid(Circuit) && Circuit->GetComponents().Num() > 0 && Circuit->IsFuseTriggered())
        {
            Circuit->ResetFuse(nullptr);
            ++ResetCount;
        }
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetNumberField(TEXT("circuits_reset"), ResetCount);
    return FAIResponse::Ok(FString::Printf(TEXT("Reset %d tripped power fuse(s)"), ResetCount), Data);
}

// ============================================================================
// POST /elevator/pay & POST /elevator/launch
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteElevatorPay(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    UFGInventoryComponent* Inventory = GetAIInventory(World);
    AFGGamePhaseManager* PhaseMgr = World ? AFGGamePhaseManager::Get(World) : nullptr;
    if (!World || !Inventory || !PhaseMgr)
    {
        return FAIResponse::Error(503, TEXT("GamePhaseManager or inventory not ready"));
    }

    if (PhaseMgr->IsLastGamePhaseReached())
    {
        return FAIResponse::Error(409, TEXT("Final Space Elevator phase already reached"));
    }

    const TSharedPtr<FJsonObject> ItemsObj = Body->GetObjectField(TEXT("items"));
    if (!ItemsObj.IsValid())
    {
        return FAIResponse::Error(400, TEXT("Missing 'items' object"));
    }

    const TArray<FItemAmount> Remaining = PhaseMgr->GetTargetGamePhaseCosts();
    int32 TotalPaid = 0;

    for (const auto& Pair : ItemsObj->Values)
    {
        const int32 Desired = static_cast<int32>(Pair.Value->AsNumber());
        if (Desired <= 0)
        {
            continue;
        }
        TSubclassOf<UFGItemDescriptor> TargetItem;
        for (const FItemAmount& Cost : Remaining)
        {
            if (Cost.ItemClass && ItemShortName(Cost.ItemClass).Equals(Pair.Key, ESearchCase::IgnoreCase))
            {
                TargetItem = Cost.ItemClass;
                break;
            }
        }
        if (!TargetItem)
        {
            continue;
        }
        const int32 Have = Inventory->GetNumItems(TargetItem);
        const int32 ToPay = FMath::Min(Desired, Have);
        if (ToPay > 0)
        {
            const int32 Paid = PhaseMgr->PayOffOnTargetGamePhase(FItemAmount(TargetItem, ToPay));
            if (Paid > 0)
            {
                Inventory->Remove(TargetItem, Paid);
                TotalPaid += Paid;
            }
        }
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetNumberField(TEXT("items_paid"), TotalPaid);
    Data->SetBoolField(TEXT("ready_to_launch"), PhaseMgr->ReadyToGoToNextGamePhase());
    return FAIResponse::Ok(FString::Printf(TEXT("Deposited %d item(s) into Space Elevator"), TotalPaid), Data);
}

FAIResponse FAIWorldBridge::ExecuteElevatorLaunch()
{
    UWorld* World = GetGameWorld();
    AFGGamePhaseManager* PhaseMgr = World ? AFGGamePhaseManager::Get(World) : nullptr;
    if (!World || !PhaseMgr)
    {
        return FAIResponse::Error(503, TEXT("GamePhaseManager not ready"));
    }

    if (!PhaseMgr->ReadyToGoToNextGamePhase())
    {
        return FAIResponse::Error(409, TEXT("Space Elevator phase is not fully paid yet"));
    }

    PhaseMgr->GoToNextGamePhase();
    return FAIResponse::Ok(TEXT("Launched Space Elevator and advanced to next game phase"));
}

// ============================================================================
// POST /move
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteMove(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    if (!World)
    {
        return FAIResponse::Error(503, TEXT("World not ready"));
    }

    const FVector Target = ReadVectorJson(Body->GetObjectField(TEXT("position")), GetAIPosition(World));
    SetAIPosition(World, Target);

    if (Body->HasField(TEXT("yaw")))
    {
        if (AActor* Owner = GetAIOwnerActor(World))
        {
            const float Yaw = static_cast<float>(Body->GetNumberField(TEXT("yaw")));
            Owner->SetActorRotation(FRotator(0.0f, Yaw, 0.0f));
        }
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetObjectField(TEXT("position"), MakeVectorJson(GetAIPosition(World)));
    return FAIResponse::Ok(TEXT("Moved AI pioneer"), Data);
}

FAIResponse FAIWorldBridge::ExecuteDropPodOpen(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    AActor* Owner = GetAIOwnerActor(World);
    UFGInventoryComponent* AIInv = GetAIInventory(World);
    if (!World || !Owner || !AIInv)
    {
        return FAIResponse::Error(503, TEXT("World, AI owner, or inventory not ready"));
    }

    const FString PodId = Body->HasField(TEXT("drop_pod_id")) ? Body->GetStringField(TEXT("drop_pod_id")) : TEXT("");
    AFGDropPod* TargetPod = nullptr;
    float BestDist = 6000.0f;
    const FVector CurPos = GetAIPosition(World);
    for (TActorIterator<AFGDropPod> It(World); It; ++It)
    {
        AFGDropPod* Pod = *It;
        if (!IsValid(Pod))
        {
            continue;
        }
        if (!PodId.IsEmpty())
        {
            if (Pod->GetName().Equals(PodId, ESearchCase::IgnoreCase))
            {
                TargetPod = Pod;
                break;
            }
        }
        else if (!Pod->HasBeenLooted())
        {
            const float Dist = FVector::Dist(Pod->GetActorLocation(), CurPos);
            if (Dist < BestDist)
            {
                BestDist = Dist;
                TargetPod = Pod;
            }
        }
    }

    if (!TargetPod)
    {
        return FAIResponse::Error(404, TEXT("Drop pod not found"));
    }

    SetAIPosition(World, TargetPod->GetActorLocation() + FVector(250.0f, 0.0f, 0.0f));
    AFGCharacterPlayer* Pioneer = Cast<AFGCharacterPlayer>(Owner);
    if (!Pioneer)
    {
        return FAIResponse::Error(500, TEXT("AI owner is not AFGCharacterPlayer"));
    }

    if (!TargetPod->HasBeenOpened())
    {
        if (!TargetPod->OpenDropPod(Pioneer))
        {
            const FFGDropPodUnlockCost Cost = TargetPod->GetUnlockCost();
            if (Cost.CostType == EFGDropPodUnlockCostType::Item)
            {
                return FAIResponse::Error(409, FString::Printf(TEXT("Cannot open drop pod: requires %dx %s"),
                    Cost.ItemCost.Amount, *ItemShortName(Cost.ItemCost.ItemClass)));
            }
            if (Cost.CostType == EFGDropPodUnlockCostType::Power)
            {
                return FAIResponse::Error(409, FString::Printf(TEXT("Cannot open drop pod: requires %.0f MW power connected"),
                    Cost.PowerConsumption));
            }
            return FAIResponse::Error(409, TEXT("Cannot open drop pod (requirements not met)"));
        }
    }

    // Loot Hard Drive / reward from the drop pod's loot inventory into AI inventory
    TSharedPtr<FJsonObject> LootedObj = MakeShared<FJsonObject>();
    int32 TotalLooted = 0;
    if (UFGInventoryComponent* LootInv = TargetPod->GetLootInventory())
    {
        const int32 NumSlots = LootInv->GetSizeLinear();
        for (int32 SlotIdx = 0; SlotIdx < NumSlots; ++SlotIdx)
        {
            FInventoryStack Stack;
            if (LootInv->GetStackFromIndex(SlotIdx, Stack) && Stack.HasItems() && Stack.Item.GetItemClass())
            {
                const int32 Added = AIInv->AddStack(Stack, true);
                if (Added > 0)
                {
                    LootInv->RemoveFromIndex(SlotIdx, Added);
                    const FString ItemName = ItemShortName(Stack.Item.GetItemClass());
                    LootedObj->SetNumberField(ItemName, Added);
                    TotalLooted += Added;
                }
            }
        }
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("drop_pod_id"), TargetPod->GetName());
    Data->SetBoolField(TEXT("opened"), TargetPod->HasBeenOpened());
    Data->SetBoolField(TEXT("looted_all"), TargetPod->HasBeenLooted());
    Data->SetObjectField(TEXT("looted"), LootedObj);
    return FAIResponse::Ok(FString::Printf(TEXT("Opened drop pod %s (looted %d item(s))"), *TargetPod->GetName(), TotalLooted), Data);
}

FAIResponse FAIWorldBridge::ExecuteMapMarker(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    if (!World)
    {
        return FAIResponse::Error(503, TEXT("World not ready"));
    }
    AFGMapManager* MapMgr = AFGMapManager::Get(World);
    if (!MapMgr)
    {
        return FAIResponse::Error(503, TEXT("MapManager not ready"));
    }
    if (!MapMgr->CanAddNewMapMarker())
    {
        return FAIResponse::Error(409, TEXT("Maximum map markers reached"));
    }

    FMapMarker Marker;
    Marker.MarkerGUID = FGuid::NewGuid();
    Marker.Location = ReadVectorJson(Body->GetObjectField(TEXT("position")), GetAIPosition(World));
    Marker.Name = Body->HasField(TEXT("name")) ? Body->GetStringField(TEXT("name")) : TEXT("AI Facility");
    Marker.CategoryName = Body->HasField(TEXT("category")) ? Body->GetStringField(TEXT("category")) : TEXT("AI Facilities");
    Marker.MapMarkerType = ERepresentationType::RT_MapMarker;
    Marker.IconID = Body->HasField(TEXT("icon_id")) ? static_cast<int32>(Body->GetNumberField(TEXT("icon_id"))) : 0;
    Marker.Color = FLinearColor(0.95f, 0.55f, 0.10f, 1.0f);
    if (Body->HasField(TEXT("color")))
    {
        const TSharedPtr<FJsonObject> CObj = Body->GetObjectField(TEXT("color"));
        if (CObj.IsValid())
        {
            Marker.Color = FLinearColor(
                CObj->HasField(TEXT("r")) ? static_cast<float>(CObj->GetNumberField(TEXT("r"))) : 0.95f,
                CObj->HasField(TEXT("g")) ? static_cast<float>(CObj->GetNumberField(TEXT("g"))) : 0.55f,
                CObj->HasField(TEXT("b")) ? static_cast<float>(CObj->GetNumberField(TEXT("b"))) : 0.10f,
                1.0f);
        }
    }
    Marker.Scale = 1.0f;
    Marker.CompassViewDistance = ECompassViewDistance::CVD_Far;

    MapMgr->Authority_UpdateMapMarker(Marker);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("guid"), Marker.MarkerGUID.ToString());
    Data->SetStringField(TEXT("name"), Marker.Name);
    Data->SetObjectField(TEXT("position"), MakeVectorJson(FVector(Marker.Location)));
    return FAIResponse::Ok(FString::Printf(TEXT("Added map marker '%s'"), *Marker.Name), Data);
}

FAIResponse FAIWorldBridge::ExecuteMapReveal(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    if (!World)
    {
        return FAIResponse::Error(503, TEXT("World not ready"));
    }
    AFGMapManager* MapMgr = AFGMapManager::Get(World);
    if (!MapMgr)
    {
        return FAIResponse::Error(503, TEXT("MapManager not ready"));
    }

    const bool bRevealAll = Body->HasField(TEXT("all")) && Body->GetBoolField(TEXT("all"));
    if (bRevealAll)
    {
        MapMgr->ReplaceFogOfWarData(0xFF);
        return FAIResponse::Ok(TEXT("Revealed entire map fog of war"));
    }

    const FVector Target = Body->HasField(TEXT("position"))
        ? ReadVectorJson(Body->GetObjectField(TEXT("position")), GetAIPosition(World))
        : GetAIPosition(World);
    const float Radius = Body->HasField(TEXT("radius")) ? static_cast<float>(Body->GetNumberField(TEXT("radius"))) : 30000.0f;
    RevealFogOfWarCircle(World, Target, Radius);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetObjectField(TEXT("position"), MakeVectorJson(Target));
    Data->SetNumberField(TEXT("radius"), Radius);
    return FAIResponse::Ok(TEXT("Revealed map fog of war region"), Data);
}

FAIResponse FAIWorldBridge::ExecuteMamResearch(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    UFGInventoryComponent* AIInv = GetAIInventory(World);
    AFGResearchManager* ResMgr = AFGResearchManager::Get(World);
    AFGSchematicManager* SchMgr = AFGSchematicManager::Get(World);
    if (!World || !AIInv || !ResMgr || !SchMgr)
    {
        return FAIResponse::Error(503, TEXT("World, inventory, ResearchManager, or SchematicManager not ready"));
    }

    const FString Target = Body->HasField(TEXT("schematic")) ? Body->GetStringField(TEXT("schematic")) : TEXT("");
    if (Target.IsEmpty())
    {
        return FAIResponse::Error(400, TEXT("Missing 'schematic' (use a MAM node schematic name or 'HardDrive')"));
    }

    // Special mode: Hard Drive analysis — consumes 1 Hard Drive from AI inventory and rolls 2 real available alternate schematics!
    if (Target.Equals(TEXT("HardDrive"), ESearchCase::IgnoreCase))
    {
        // Locate Desc_HardDrive_C in AI inventory
        TSubclassOf<UFGItemDescriptor> HardDriveClass = nullptr;
        const int32 NumSlots = AIInv->GetSizeLinear();
        for (int32 SlotIdx = 0; SlotIdx < NumSlots; ++SlotIdx)
        {
            FInventoryStack Stack;
            if (AIInv->GetStackFromIndex(SlotIdx, Stack) && Stack.HasItems() && Stack.Item.GetItemClass())
            {
                if (ItemShortName(Stack.Item.GetItemClass()).Equals(TEXT("HardDrive"), ESearchCase::IgnoreCase))
                {
                    HardDriveClass = Stack.Item.GetItemClass();
                    break;
                }
            }
        }
        if (!HardDriveClass)
        {
            return FAIResponse::Error(409, TEXT("Missing HardDrive in AI inventory"));
        }

        TArray<TSubclassOf<UFGSchematic>> Rolled;
        if (!ResMgr->GetAvailableAlternateSchematics({}, 2, Rolled) || Rolled.Num() == 0)
        {
            return FAIResponse::Error(409, TEXT("No alternate schematics currently available to roll"));
        }

        TArray<FItemAmount> Consume;
        Consume.Add(FItemAmount(HardDriveClass, 1));
        RemoveInventoryItems(AIInv, Consume);

        TArray<TSharedPtr<FJsonValue>> OptArr;
        for (TSubclassOf<UFGSchematic> Alt : Rolled)
        {
            if (Alt)
            {
                TSharedPtr<FJsonObject> AObj = MakeShared<FJsonObject>();
                AObj->SetStringField(TEXT("schematic"), SchematicShortName(Alt));
                AObj->SetStringField(TEXT("name"), UFGSchematic::GetSchematicDisplayName(Alt).ToString());
                OptArr.Add(MakeShared<FJsonValueObject>(AObj));
            }
        }
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField(TEXT("options"), OptArr);
        return FAIResponse::Ok(TEXT("Scanned 1 Hard Drive; call /mam/claim_hard_drive with one of the rolled schematics"), Data);
    }

    // Standard MAM tree node research (with optional 'tree' filter to disambiguate duplicate display names)
    const FString TreeFilter = Body->HasField(TEXT("tree")) ? Body->GetStringField(TEXT("tree")) : TEXT("");
    ResMgr->UpdateUnlockedResearchTrees();
    TSubclassOf<UFGSchematic> FoundSchematic = nullptr;
    TArray<TSubclassOf<UFGResearchTree>> AllTrees;
    ResMgr->GetAllResearchTrees(AllTrees);
    for (TSubclassOf<UFGResearchTree> Tree : AllTrees)
    {
        if (!Tree) continue;
        if (!TreeFilter.IsEmpty())
        {
            const FString TreeName = UFGResearchTree::GetDisplayName(Tree).ToString();
            if (!TreeName.Contains(TreeFilter, ESearchCase::IgnoreCase))
            {
                continue;
            }
        }
        for (UFGResearchTreeNode* Node : UFGResearchTree::GetNodes(Tree))
        {
            if (!IsValid(Node)) continue;
            TSubclassOf<UFGSchematic> S = Node->GetNodeSchematic();
            if (!S) continue;
            if (SchematicShortName(S).Equals(Target, ESearchCase::IgnoreCase) ||
                UFGSchematic::GetSchematicDisplayName(S).ToString().Equals(Target, ESearchCase::IgnoreCase))
            {
                FoundSchematic = S;
                break;
            }
        }
        if (FoundSchematic) break;
    }

    if (!FoundSchematic)
    {
        return FAIResponse::Error(404, FString::Printf(TEXT("MAM research schematic not found: %s"), *Target));
    }
    if (SchMgr->IsSchematicPurchased(FoundSchematic))
    {
        return FAIResponse::Ok(FString::Printf(TEXT("MAM schematic already researched: %s"), *SchematicShortName(FoundSchematic)));
    }
    if (!ResMgr->CanResearchBeInitiated(FoundSchematic))
    {
        return FAIResponse::Error(409, FString::Printf(TEXT("MAM research prerequisites not met for: %s"), *SchematicShortName(FoundSchematic)));
    }

    const TArray<FItemAmount> Costs = UFGSchematic::GetCost(FoundSchematic);
    FString MissingMsg;
    if (!HasInventoryItems(AIInv, Costs, MissingMsg))
    {
        return FAIResponse::Error(409, MissingMsg);
    }

    RemoveInventoryItems(AIInv, Costs);
    SchMgr->GiveAccessToSchematic(FoundSchematic, nullptr);
    ResMgr->UpdateUnlockedResearchTrees();

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("schematic"), SchematicShortName(FoundSchematic));
    Data->SetStringField(TEXT("name"), UFGSchematic::GetSchematicDisplayName(FoundSchematic).ToString());
    return FAIResponse::Ok(FString::Printf(TEXT("Completed MAM research: %s"), *UFGSchematic::GetSchematicDisplayName(FoundSchematic).ToString()), Data);
}

FAIResponse FAIWorldBridge::ExecuteMamClaimHardDrive(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    AFGResearchManager* ResMgr = AFGResearchManager::Get(World);
    AFGSchematicManager* SchMgr = AFGSchematicManager::Get(World);
    if (!World || !ResMgr || !SchMgr)
    {
        return FAIResponse::Error(503, TEXT("World, ResearchManager, or SchematicManager not ready"));
    }

    const FString Target = Body->HasField(TEXT("schematic")) ? Body->GetStringField(TEXT("schematic")) : TEXT("");
    if (Target.IsEmpty())
    {
        return FAIResponse::Error(400, TEXT("Missing 'schematic' to claim"));
    }

    // Search all available alternate schematics + unclaimed hard drives for the requested schematic
    TSubclassOf<UFGSchematic> Chosen = nullptr;
    TArray<TSubclassOf<UFGSchematic>> AllSchematics;
    SchMgr->GetAllSchematics(AllSchematics);
    for (TSubclassOf<UFGSchematic> S : AllSchematics)
    {
        if (!S) continue;
        if (SchematicShortName(S).Equals(Target, ESearchCase::IgnoreCase) ||
            UFGSchematic::GetSchematicDisplayName(S).ToString().Equals(Target, ESearchCase::IgnoreCase))
        {
            Chosen = S;
            break;
        }
    }
    if (!Chosen)
    {
        return FAIResponse::Error(404, FString::Printf(TEXT("Alternate schematic not found: %s"), *Target));
    }
    if (SchMgr->IsSchematicPurchased(Chosen))
    {
        return FAIResponse::Ok(FString::Printf(TEXT("Schematic already unlocked: %s"), *SchematicShortName(Chosen)));
    }

    SchMgr->GiveAccessToSchematic(Chosen, nullptr);
    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("schematic"), SchematicShortName(Chosen));
    Data->SetStringField(TEXT("name"), UFGSchematic::GetSchematicDisplayName(Chosen).ToString());
    return FAIResponse::Ok(FString::Printf(TEXT("Claimed Hard Drive alternate schematic: %s"), *UFGSchematic::GetSchematicDisplayName(Chosen).ToString()), Data);
}

// ============================================================================
// POST /connect/rail (Railway track spline between buildings or world positions)
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteConnectRail(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    AActor* Owner = GetAIOwnerActor(World);
    if (!World || !Owner)
    {
        return FAIResponse::Error(503, TEXT("World or AI owner not ready"));
    }

    AActor* FromActor = nullptr;
    AActor* ToActor = nullptr;
    FVector StartLoc = FVector::ZeroVector;
    FVector EndLoc = FVector::ZeroVector;
    bool bHasStart = false;
    bool bHasEnd = false;

    if (Body->HasField(TEXT("from_building")) && !Body->GetStringField(TEXT("from_building")).IsEmpty())
    {
        FromActor = FindBuildingById(World, Body->GetStringField(TEXT("from_building")));
        if (!FromActor)
        {
            return FAIResponse::Error(400, TEXT("Unknown from_building"));
        }
        TArray<UFGRailroadTrackConnectionComponent*> Conns;
        FromActor->GetComponents<UFGRailroadTrackConnectionComponent>(Conns);
        for (UFGRailroadTrackConnectionComponent* C : Conns)
        {
            if (C && !C->IsConnected())
            {
                StartLoc = C->GetComponentLocation();
                bHasStart = true;
                break;
            }
        }
        if (!bHasStart && Conns.Num() > 0 && Conns[0])
        {
            StartLoc = Conns[0]->GetComponentLocation();
            bHasStart = true;
        }
    }
    if (!bHasStart && Body->HasField(TEXT("from_position")))
    {
        const TSharedPtr<FJsonObject> P = Body->GetObjectField(TEXT("from_position"));
        if (P.IsValid())
        {
            StartLoc = FVector(P->GetNumberField(TEXT("x")), P->GetNumberField(TEXT("y")), P->GetNumberField(TEXT("z")));
            bHasStart = true;
        }
    }

    if (Body->HasField(TEXT("to_building")) && !Body->GetStringField(TEXT("to_building")).IsEmpty())
    {
        ToActor = FindBuildingById(World, Body->GetStringField(TEXT("to_building")));
        if (!ToActor)
        {
            return FAIResponse::Error(400, TEXT("Unknown to_building"));
        }
        TArray<UFGRailroadTrackConnectionComponent*> Conns;
        ToActor->GetComponents<UFGRailroadTrackConnectionComponent>(Conns);
        for (UFGRailroadTrackConnectionComponent* C : Conns)
        {
            if (C && !C->IsConnected())
            {
                EndLoc = C->GetComponentLocation();
                bHasEnd = true;
                break;
            }
        }
        if (!bHasEnd && Conns.Num() > 0 && Conns[0])
        {
            EndLoc = Conns[0]->GetComponentLocation();
            bHasEnd = true;
        }
    }
    if (!bHasEnd && Body->HasField(TEXT("to_position")))
    {
        const TSharedPtr<FJsonObject> P = Body->GetObjectField(TEXT("to_position"));
        if (P.IsValid())
        {
            EndLoc = FVector(P->GetNumberField(TEXT("x")), P->GetNumberField(TEXT("y")), P->GetNumberField(TEXT("z")));
            bHasEnd = true;
        }
    }

    if (!bHasStart || !bHasEnd)
    {
        return FAIResponse::Error(400, TEXT("Provide from_building/from_position and to_building/to_position"));
    }

    TSubclassOf<UFGRecipe> TrackRecipe = FindBuildableRecipeByType(World, TEXT("RailroadTrack"));
    if (!TrackRecipe)
    {
        return FAIResponse::Error(409, TEXT("RailroadTrack recipe not unlocked"));
    }

    AFGRailroadTrackHologram* TrackHolo = Cast<AFGRailroadTrackHologram>(
        AFGHologram::SpawnHologramFromRecipe(TrackRecipe, Owner, StartLoc, Cast<APawn>(Owner)));
    if (!TrackHolo)
    {
        return FAIResponse::Error(500, TEXT("Failed to spawn railroad track hologram"));
    }

    TrackHolo->ResetConstructDisqualifiers();
    TrackHolo->SetActorHiddenInGame(false);

    FHitResult StartHit;
    StartHit.bBlockingHit = true;
    StartHit.Location = StartLoc;
    StartHit.ImpactPoint = StartLoc;
    StartHit.ImpactNormal = FVector::UpVector;
    StartHit.Normal = FVector::UpVector;
    if (FromActor)
    {
        StartHit.Component = FromActor->FindComponentByClass<UPrimitiveComponent>();
        StartHit.HitObjectHandle = FActorInstanceHandle(FromActor);
    }
    TrackHolo->PreHologramPlacement(StartHit, true);
    if (!FromActor || !TrackHolo->TrySnapToActor(StartHit))
    {
        TrackHolo->SetHologramLocationAndRotation(StartHit);
    }
    TrackHolo->PostHologramPlacement(StartHit, true);
    TrackHolo->DoMultiStepPlacement(false);

    FHitResult EndHit;
    EndHit.bBlockingHit = true;
    EndHit.Location = EndLoc;
    EndHit.ImpactPoint = EndLoc;
    EndHit.ImpactNormal = FVector::UpVector;
    EndHit.Normal = FVector::UpVector;
    if (ToActor)
    {
        EndHit.Component = ToActor->FindComponentByClass<UPrimitiveComponent>();
        EndHit.HitObjectHandle = FActorInstanceHandle(ToActor);
    }
    TrackHolo->PreHologramPlacement(EndHit, true);
    if (!ToActor || !TrackHolo->TrySnapToActor(EndHit))
    {
        TrackHolo->SetHologramLocationAndRotation(EndHit);
    }
    TrackHolo->PostHologramPlacement(EndHit, true);
    TrackHolo->SetActorHiddenInGame(false);
    TrackHolo->ValidatePlacementAndCost(GetAIInventory(World));

    if (!TrackHolo->CanConstruct())
    {
        TArray<TSubclassOf<UFGConstructDisqualifier>> Disqualifiers;
        TrackHolo->GetConstructDisqualifiers(Disqualifiers);
        TArray<FString> Reasons;
        for (TSubclassOf<UFGConstructDisqualifier> D : Disqualifiers)
        {
            if (D && !D->GetName().Contains(TEXT("FGCDInitializing")))
            {
                Reasons.Add(D->GetName());
            }
        }
        if (Reasons.Num() > 0)
        {
            TrackHolo->Destroy();
            return FAIResponse::Error(409, FString::Printf(TEXT("Rail placement invalid: %s"), *FString::Join(Reasons, TEXT(", "))));
        }
    }

    TArray<AActor*> Constructed;
    FNetConstructionID NetId;
    AActor* BuiltTrack = TrackHolo->Construct(Constructed, NetId);
    TrackHolo->Destroy();

    if (!BuiltTrack)
    {
        return FAIResponse::Error(409, TEXT("RailroadTrack construction failed"));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("id"), BuiltTrack->GetName());
    return FAIResponse::Ok(FString::Printf(TEXT("Constructed railroad track %s"), *BuiltTrack->GetName()), Data);
}

// ============================================================================
// POST /train/timetable (Configure train stops, name, and self-driving autopilot)
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteTrainTimetable(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    AFGRailroadSubsystem* RailSub = World ? AFGRailroadSubsystem::Get(World) : nullptr;
    if (!World || !RailSub)
    {
        return FAIResponse::Error(503, TEXT("World or RailroadSubsystem not ready"));
    }

    TArray<AFGTrain*> Trains;
    RailSub->GetAllTrains(Trains);
    if (Trains.Num() == 0)
    {
        return FAIResponse::Error(404, TEXT("No trains exist in world"));
    }

    AFGTrain* TargetTrain = nullptr;
    const FString TrainId = Body->HasField(TEXT("train_id")) ? Body->GetStringField(TEXT("train_id")) : TEXT("");
    const FString TrainName = Body->HasField(TEXT("train_name")) ? Body->GetStringField(TEXT("train_name")) : TEXT("");
    for (AFGTrain* T : Trains)
    {
        if (!IsValid(T)) continue;
        if (!TrainId.IsEmpty() && T->GetName().Equals(TrainId, ESearchCase::IgnoreCase))
        {
            TargetTrain = T;
            break;
        }
        if (!TrainName.IsEmpty() && T->GetTrainName().ToString().Equals(TrainName, ESearchCase::IgnoreCase))
        {
            TargetTrain = T;
            break;
        }
    }
    if (!TargetTrain)
    {
        TargetTrain = Trains[0];
    }

    if (Body->HasField(TEXT("new_name")) && !Body->GetStringField(TEXT("new_name")).IsEmpty())
    {
        TargetTrain->SetTrainName(FText::FromString(Body->GetStringField(TEXT("new_name"))));
    }

    TArray<AFGTrainStationIdentifier*> AllStations;
    RailSub->GetAllTrainStations(AllStations);

    if (Body->HasField(TEXT("stops")))
    {
        const TArray<TSharedPtr<FJsonValue>>& StopsJson = Body->GetArrayField(TEXT("stops"));
        TArray<FTimeTableStop> Stops;
        for (const TSharedPtr<FJsonValue>& Val : StopsJson)
        {
            const FString Key = Val->AsString();
            AFGTrainStationIdentifier* Matched = nullptr;
            for (AFGTrainStationIdentifier* S : AllStations)
            {
                if (!IsValid(S)) continue;
                if (S->GetStationName().ToString().Equals(Key, ESearchCase::IgnoreCase) ||
                    (S->GetStation() && S->GetStation()->GetName().Equals(Key, ESearchCase::IgnoreCase)))
                {
                    Matched = S;
                    break;
                }
            }
            if (!Matched)
            {
                return FAIResponse::Error(404, FString::Printf(TEXT("Train station not found: %s"), *Key));
            }
            FTimeTableStop Stop;
            Stop.Station = Matched;
            Stops.Add(Stop);
        }

        AFGRailroadTimeTable* TT = TargetTrain->HasTimeTable() ? TargetTrain->GetTimeTable() : TargetTrain->NewTimeTable();
        if (!TT)
        {
            return FAIResponse::Error(500, TEXT("Failed to create train timetable"));
        }
        TT->SetStops(Stops);
    }

    const bool bSelfDriving = Body->HasField(TEXT("self_driving")) ? Body->GetBoolField(TEXT("self_driving")) : true;
    TargetTrain->SetSelfDrivingEnabled(bSelfDriving);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("train_id"), TargetTrain->GetName());
    Data->SetStringField(TEXT("train_name"), TargetTrain->GetTrainName().ToString());
    Data->SetBoolField(TEXT("self_driving"), bSelfDriving);
    return FAIResponse::Ok(FString::Printf(TEXT("Configured timetable for train %s"), *TargetTrain->GetName()), Data);
}

// ============================================================================
// POST /sink/buy (Purchase AWESOME Shop schematic using Sink Coupons)
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteSinkBuy(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    AFGResourceSinkSubsystem* SinkSub = World ? AFGResourceSinkSubsystem::Get(World) : nullptr;
    AFGSchematicManager* SchMgr = World ? AFGSchematicManager::Get(World) : nullptr;
    if (!World || !SinkSub || !SchMgr)
    {
        return FAIResponse::Error(503, TEXT("World, ResourceSinkSubsystem, or SchematicManager not ready"));
    }

    const FString Target = Body->HasField(TEXT("schematic")) ? Body->GetStringField(TEXT("schematic")) : TEXT("");
    if (Target.IsEmpty())
    {
        return FAIResponse::Error(400, TEXT("Missing 'schematic' to buy from AWESOME Shop"));
    }

    TSubclassOf<UFGSchematic> Chosen = nullptr;
    TArray<TSubclassOf<UFGSchematic>> AllSchematics;
    SchMgr->GetAllSchematics(AllSchematics);
    for (TSubclassOf<UFGSchematic> S : AllSchematics)
    {
        if (!S) continue;
        if (SchematicShortName(S).Equals(Target, ESearchCase::IgnoreCase) ||
            UFGSchematic::GetSchematicDisplayName(S).ToString().Equals(Target, ESearchCase::IgnoreCase))
        {
            Chosen = S;
            break;
        }
    }
    if (!Chosen)
    {
        return FAIResponse::Error(404, FString::Printf(TEXT("AWESOME Shop schematic not found: %s"), *Target));
    }
    if (SchMgr->IsSchematicPurchased(Chosen))
    {
        return FAIResponse::Ok(FString::Printf(TEXT("Schematic already owned: %s"), *SchematicShortName(Chosen)));
    }

    int32 CouponCost = 0;
    for (const FItemAmount& Cost : UFGSchematic::GetCost(Chosen))
    {
        CouponCost += Cost.Amount;
    }
    const int32 HaveCoupons = SinkSub->GetNumCoupons();
    if (HaveCoupons < CouponCost)
    {
        return FAIResponse::Error(409, FString::Printf(TEXT("Not enough AWESOME Sink coupons: need %d, have %d"), CouponCost, HaveCoupons));
    }

    if (CouponCost > 0)
    {
        SinkSub->RemoveResourceSinkCoupons(CouponCost);
    }
    SchMgr->GiveAccessToSchematic(Chosen, nullptr);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("schematic"), SchematicShortName(Chosen));
    Data->SetNumberField(TEXT("coupons_spent"), CouponCost);
    Data->SetNumberField(TEXT("coupons_remaining"), SinkSub->GetNumCoupons());
    return FAIResponse::Ok(FString::Printf(TEXT("Purchased AWESOME Shop schematic: %s"), *UFGSchematic::GetSchematicDisplayName(Chosen).ToString()), Data);
}

// ============================================================================
// POST /ficsmas/calendar (Open an unlocked FICSMAS Advent Calendar day 1..25)
// ============================================================================
FAIResponse FAIWorldBridge::ExecuteFicsmasCalendar(const TSharedPtr<FJsonObject>& Body)
{
    UWorld* World = GetGameWorld();
    AFGEventSubsystem* EvSub = World ? AFGEventSubsystem::Get(World) : nullptr;
    UFGInventoryComponent* Inventory = GetAIInventory(World);
    AFGUnlockSubsystem* UnlockSub = World ? AFGUnlockSubsystem::Get(World) : nullptr;
    if (!World || !EvSub || !Inventory)
    {
        return FAIResponse::Error(503, TEXT("World, EventSubsystem, or AI inventory not ready"));
    }

    if (!EvSub->IsEventActive(EEvents::EV_Christmas))
    {
        return FAIResponse::Error(409, TEXT("FICSMAS seasonal event is not currently active"));
    }

    const int32 Day = Body->HasField(TEXT("day")) ? static_cast<int32>(Body->GetNumberField(TEXT("day"))) : 1;
    if (Day < 1 || Day > 25)
    {
        return FAIResponse::Error(400, TEXT("Day must be between 1 and 25"));
    }
    if (!EvSub->CanOpenCalendarSlot(EEvents::EV_Christmas, Day))
    {
        return FAIResponse::Error(409, FString::Printf(TEXT("FICSMAS calendar day %d is not unlocked yet"), Day));
    }

    TSubclassOf<UFGCalendarRewards> RewardsCls = EvSub->GetCalendarRewardsClass();
    if (!RewardsCls)
    {
        return FAIResponse::Error(500, TEXT("FICSMAS CalendarRewards class not configured"));
    }

    FCalendarData CalData;
    if (const FCalendarData* Existing = EvSub->GetStoredCalendarData(RewardsCls))
    {
        CalData = *Existing;
    }
    const int32 SlotIdx = Day - 1;
    if (CalData.OpenedSlotsInCalendar.Contains(SlotIdx))
    {
        return FAIResponse::Ok(FString::Printf(TEXT("FICSMAS calendar day %d already opened"), Day));
    }

    TMap<FString, int32> GrantedItems;
    auto GrantUnlock = [&](UFGUnlock* Unlock)
    {
        if (!Unlock) return;
        if (UFGUnlockGiveItem* GiveItem = Cast<UFGUnlockGiveItem>(Unlock))
        {
            for (const FItemAmount& Amt : GiveItem->GetItemsToGive())
            {
                if (Amt.ItemClass && Amt.Amount > 0)
                {
                    FInventoryStack Stack(Amt.Amount, Amt.ItemClass);
                    const int32 Added = Inventory->AddStack(Stack, true);
                    if (Added > 0)
                    {
                        GrantedItems.FindOrAdd(ItemShortName(Amt.ItemClass)) += Added;
                    }
                }
            }
        }
        else if (UnlockSub)
        {
            Unlock->Apply(UnlockSub);
        }
    };

    UFGUnlock* Primary = UFGCalendarRewards::GetSlotUnlock(RewardsCls, SlotIdx);
    if (!Primary)
    {
        TArray<UFGUnlock*> RandUnlocks = UFGCalendarRewards::GetRandomUnlocks(RewardsCls);
        if (RandUnlocks.Num() > 0)
        {
            Primary = RandUnlocks[SlotIdx % RandUnlocks.Num()];
        }
    }
    GrantUnlock(Primary);
    GrantUnlock(UFGCalendarRewards::GetSecondarySlotUnlock(RewardsCls, SlotIdx));

    CalData.OpenedSlotsInCalendar.Add(SlotIdx);
    EvSub->StoreCalendarData(RewardsCls, CalData);

    TSharedPtr<FJsonObject> ItemsObj = MakeShared<FJsonObject>();
    for (const auto& Pair : GrantedItems)
    {
        ItemsObj->SetNumberField(Pair.Key, Pair.Value);
    }
    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetNumberField(TEXT("day"), Day);
    Data->SetObjectField(TEXT("granted_items"), ItemsObj);
    return FAIResponse::Ok(FString::Printf(TEXT("Opened FICSMAS Advent Calendar day %d"), Day), Data);
}
