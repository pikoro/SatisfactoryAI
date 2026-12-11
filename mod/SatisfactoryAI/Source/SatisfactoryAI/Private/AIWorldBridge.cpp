#include "AIWorldBridge.h"

#include "Buildables/FGBuildable.h"
#include "Buildables/FGBuildableConveyorBelt.h"
#include "Buildables/FGBuildableFactory.h"
#include "Buildables/FGBuildableGeneratorFuel.h"
#include "Buildables/FGBuildableManufacturer.h"
#include "Buildables/FGBuildableResourceExtractor.h"
#include "Buildables/FGBuildableStorage.h"
#include "Buildables/FGBuildableWire.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FGCharacterPlayer.h"
#include "FGChatManager.h"
#include "FGCircuitConnectionComponent.h"
#include "FGCircuitSubsystem.h"
#include "FGCreatureSubsystem.h"
#include "FGFactoryConnectionComponent.h"
#include "FGInventoryComponent.h"
#include "FGPlayerController.h"
#include "FGPlayerState.h"
#include "FGPowerCircuit.h"
#include "FGPowerConnectionComponent.h"
#include "FGPowerInfoComponent.h"
#include "FGRecipe.h"
#include "FGRecipeManager.h"
#include "FGSchematic.h"
#include "FGSchematicManager.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "Hologram/FGBuildableHologram.h"
#include "Hologram/FGConveyorBeltHologram.h"
#include "Hologram/FGHologram.h"
#include "Hologram/FGResourceExtractorHologram.h"
#include "Hologram/FGWireHologram.h"
#include "FGConstructDisqualifier.h"
#include "Resources/FGItemDescriptor.h"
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
            return Pioneer;
        }
    }
    for (TActorIterator<AFGCharacterPlayer> It(World); It; ++It)
    {
        return *It;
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

    FActorSpawnParameters Params;
    Params.Name = TEXT("SatisfactoryAI_AgentAnchor");
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    // Anchor at HUB or world origin so resource node radius starts near the base
    FVector SpawnLoc = FVector::ZeroVector;
    for (TActorIterator<AFGBuildable> It(World); It; ++It)
    {
        if (NormalizeClassName(It->GetClass()).Contains(TEXT("Hub")))
        {
            SpawnLoc = It->GetActorLocation();
            break;
        }
    }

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
    UE_LOG(LogTemp, Log, TEXT("[SatisfactoryAI] Spawned dedicated-server AI anchor & inventory at %s"), *SpawnLoc.ToString());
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

void FAIWorldBridge::SetAIPosition(UWorld* World, const FVector& NewLocation)
{
    if (!World)
    {
        return;
    }
    // On dedicated servers, only move the AI anchor actor so human observers are never teleported
    if (AActor* Owner = GetAIOwnerActor(World))
    {
        Owner->SetActorLocation(NewLocation);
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

AFGResourceNode* FAIWorldBridge::FindResourceNodeById(UWorld* World, const FString& NodeId) const
{
    if (!World)
    {
        return nullptr;
    }
    for (TActorIterator<AFGResourceNode> It(World); It; ++It)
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
            if (R->GetName().StartsWith(TEXT("Recipe_Build_")) || RName.Contains(TEXT("Mk")))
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

    // 4. Nearby resource nodes (within 500m of AI anchor to keep payload compact)
    constexpr double NodeSearchRadiusCm = 50000.0;
    TArray<TSharedPtr<FJsonValue>> NodesArr;
    for (TActorIterator<AFGResourceNode> It(World); It; ++It)
    {
        AFGResourceNode* Node = *It;
        if (!Node || FVector::Dist(AILoc, Node->GetActorLocation()) > NodeSearchRadiusCm)
        {
            continue;
        }
        TSharedPtr<FJsonObject> NObj = MakeShared<FJsonObject>();
        NObj->SetStringField(TEXT("id"), Node->GetName());
        NObj->SetStringField(TEXT("resource"), ItemShortName(Node->GetResourceClass()));
        NObj->SetStringField(TEXT("purity"), PurityToString(Node->GetResourcePurity()));
        NObj->SetObjectField(TEXT("position"), MakeVectorJson(Node->GetActorLocation()));
        NObj->SetBoolField(TEXT("occupied"), Node->IsOccupied());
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
        }
        else
        {
            BObj->SetNumberField(TEXT("clock_speed"), 1.0);
            BObj->SetBoolField(TEXT("powered"), false);
        }

        if (AFGBuildableManufacturer* Manuf = Cast<AFGBuildableManufacturer>(B))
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
    AFGResourceNode* Node = FindResourceNodeById(World, NodeId);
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

    AFGResourceNode* TargetNode = nullptr;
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

    if (TargetNode)
    {
        HitResult.HitObjectHandle = FActorInstanceHandle(TargetNode);
        HitResult.Component = TargetNode->FindComponentByClass<UPrimitiveComponent>();
    }
    else
    {
        // Snap ground buildings onto terrain surface via wide WorldStatic vertical trace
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
        }
    }

    Hologram->ResetConstructDisqualifiers();
    const bool bSnapped = Hologram->TrySnapToActor(HitResult);
    if (!bSnapped)
    {
        Hologram->SetHologramLocationAndRotation(HitResult);
        if (!TargetNode)
        {
            Hologram->SetActorLocationAndRotation(Location, FRotator(0.0f, Yaw, 0.0f));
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
    SetAIPosition(World, Built->GetActorLocation());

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

    if (Body->HasField(TEXT("clock_speed")))
    {
        if (AFGBuildableFactory* Factory = Cast<AFGBuildableFactory>(Building))
        {
            const float Potential = FMath::Clamp(static_cast<float>(Body->GetNumberField(TEXT("clock_speed"))), 0.01f, 2.5f);
            Factory->SetPendingPotential(Potential);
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

    AFGBuildable* From = FindBuildingById(World, Body->GetStringField(TEXT("from_building")));
    AFGBuildable* To = FindBuildingById(World, Body->GetStringField(TEXT("to_building")));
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

    FHitResult StartHit;
    StartHit.Location = OutConn->GetComponentLocation();
    StartHit.ImpactPoint = OutConn->GetComponentLocation();
    StartHit.Component = From->FindComponentByClass<UPrimitiveComponent>();
    StartHit.HitObjectHandle = FActorInstanceHandle(From);
    BeltHolo->SetHologramLocationAndRotation(StartHit);
    BeltHolo->DoMultiStepPlacement(false);

    FHitResult EndHit;
    EndHit.bBlockingHit = true;
    EndHit.Location = InConn->GetComponentLocation();
    EndHit.ImpactPoint = InConn->GetComponentLocation();
    EndHit.Component = To->FindComponentByClass<UPrimitiveComponent>();
    EndHit.HitObjectHandle = FActorInstanceHandle(To);
    BeltHolo->SetHologramLocationAndRotation(EndHit);
    BeltHolo->ValidatePlacementAndCost(GetAIInventory(World));
    if (!BeltHolo->CanConstruct())
    {
        BeltHolo->Destroy();
        return FAIResponse::Error(409, TEXT("Belt placement invalid (distance/angle/clearance)"));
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

    AFGBuildable* From = FindBuildingById(World, Body->GetStringField(TEXT("from_building")));
    AFGBuildable* To = FindBuildingById(World, Body->GetStringField(TEXT("to_building")));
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

    FHitResult StartHit;
    StartHit.Location = ConnA->GetComponentLocation();
    StartHit.ImpactPoint = ConnA->GetComponentLocation();
    StartHit.Component = From->FindComponentByClass<UPrimitiveComponent>();
    StartHit.HitObjectHandle = FActorInstanceHandle(From);
    WireHolo->SetHologramLocationAndRotation(StartHit);
    WireHolo->DoMultiStepPlacement(false);

    FHitResult EndHit;
    EndHit.bBlockingHit = true;
    EndHit.Location = ConnB->GetComponentLocation();
    EndHit.ImpactPoint = ConnB->GetComponentLocation();
    EndHit.Component = To->FindComponentByClass<UPrimitiveComponent>();
    EndHit.HitObjectHandle = FActorInstanceHandle(To);
    WireHolo->SetHologramLocationAndRotation(EndHit);
    WireHolo->ValidatePlacementAndCost(GetAIInventory(World));
    if (!WireHolo->CanConstruct())
    {
        WireHolo->Destroy();
        return FAIResponse::Error(409, TEXT("Wire placement invalid (distance/max connections)"));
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
