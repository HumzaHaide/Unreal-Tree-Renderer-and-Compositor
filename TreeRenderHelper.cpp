#include "TreeRenderHelper.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "Editor.h"
#include "TreeRenderQueue.h"

void UTreeRenderHelper::CheckSceneActors()
{
    UE_LOG(LogTemp, Warning, TEXT("===================================="));
    UE_LOG(LogTemp, Warning, TEXT("TREE COMPOSITOR - SCENE CHECK"));
    UE_LOG(LogTemp, Warning, TEXT("===================================="));

    // Get the currently open Unreal level.
    // Get the currently open Unreal Editor world.
    UWorld* World = nullptr;

    if (GEditor != nullptr)
    {
        World = GEditor->GetEditorWorldContext().World();
    }

    if (World == nullptr)
    {
        UE_LOG(LogTemp, Error, TEXT("Could not find the current world."));
        return;
    }

    // These are the four actors our compositor needs.
    bool bFoundCamera = false;
    bool bFoundTree = false;
    bool bFoundPlane = false;
    bool bFoundHDRI = false;

    // Look through every actor in the current level.
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* Actor = *It;

        if (Actor == nullptr)
        {
            continue;
        }

        // Get the name displayed in the Unreal Editor.
        FString ActorLabel = Actor->GetActorLabel();

        UE_LOG(
            LogTemp,
            Display,
            TEXT("Found actor: %s"),
            *ActorLabel
        );

        // Check whether this actor matches our requirements.
        if (ActorLabel.Contains(TEXT("CineCameraActor"), ESearchCase::IgnoreCase))
        {
            bFoundCamera = true;
        }

        if (ActorLabel.Contains(TEXT("SM_HP_Tree"), ESearchCase::IgnoreCase))
        {
            bFoundTree = true;
        }

        if (ActorLabel.Contains(TEXT("Plane"), ESearchCase::IgnoreCase))
        {
            bFoundPlane = true;
        }

        if (ActorLabel.Contains(TEXT("HDRIBackdrop"), ESearchCase::IgnoreCase))
        {
            bFoundHDRI = true;
        }
    }

    // Report the results.
    UE_LOG(LogTemp, Warning, TEXT("========== RESULTS =========="));

    UE_LOG(LogTemp, Warning, TEXT("Camera: %s"), bFoundCamera ? TEXT("FOUND") : TEXT("MISSING"));
    UE_LOG(LogTemp, Warning, TEXT("Tree: %s"), bFoundTree ? TEXT("FOUND") : TEXT("MISSING"));
    UE_LOG(LogTemp, Warning, TEXT("Plane: %s"), bFoundPlane ? TEXT("FOUND") : TEXT("MISSING"));
    UE_LOG(LogTemp, Warning, TEXT("HDRI: %s"), bFoundHDRI ? TEXT("FOUND") : TEXT("MISSING"));

    if (bFoundCamera && bFoundTree && bFoundPlane && bFoundHDRI)
    {
        UE_LOG(LogTemp, Warning, TEXT("SUCCESS: All required actors were found!"));
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("ERROR: One or more required actors are missing."));
    }
}

// ============================================================
// TREE VISIBILITY TEST
// ============================================================

static void RunTreeVisibilityTest()
{
    if (GEditor == nullptr)
    {
        UE_LOG(LogTemp, Error, TEXT("Editor is unavailable."));
        return;
    }

    UWorld* World = GEditor->GetEditorWorldContext().World();

    if (World == nullptr)
    {
        UE_LOG(LogTemp, Error, TEXT("Could not find editor world."));
        return;
    }

    AActor* TreeActor = nullptr;

    // Find the tree in the current level.
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* Actor = *It;

        if (Actor && Actor->GetActorLabel().Contains(
            TEXT("SM_HP_Tree"),
            ESearchCase::IgnoreCase))
        {
            TreeActor = Actor;
            break;
        }
    }

    if (TreeActor == nullptr)
    {
        UE_LOG(LogTemp, Error, TEXT("Could not find SM_HP_Tree."));
        return;
    }

    // Reverse the tree's current hidden state.
    const bool bNewHiddenState = !TreeActor->IsHidden();

    TreeActor->SetActorHiddenInGame(bNewHiddenState);
    TreeActor->SetIsTemporarilyHiddenInEditor(bNewHiddenState);

    if (bNewHiddenState)
    {
        UE_LOG(LogTemp, Warning, TEXT("TREE COMPOSITOR: Tree is now HIDDEN."));
    }
    else
    {
        UE_LOG(LogTemp, Warning, TEXT("TREE COMPOSITOR: Tree is now VISIBLE."));
    }
}

// Register console command.
static FAutoConsoleCommand TreeVisibilityTestCommand(
    TEXT("TreeCompositor.TestVisibility"),
    TEXT("Toggles visibility of the tree actor."),
    FConsoleCommandDelegate::CreateStatic(&RunTreeVisibilityTest)
);
static void RunTreeRenderTest()
{
    FTreeRenderQueue::StartCompositeRender();
}

static FAutoConsoleCommand TreeRenderTestCommand(
    TEXT("TreeCompositor.TestRender"),
    TEXT("Tests the Movie Render Queue integration."),
    FConsoleCommandDelegate::CreateStatic(&RunTreeRenderTest)
);

