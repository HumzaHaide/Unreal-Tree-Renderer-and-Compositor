
#pragma once

#include "CoreMinimal.h"
#include "EditorSubsystem.h"

#include "TreeRenderHelper.generated.h"

UCLASS()
class MYPROJECT2_API UTreeRenderHelper : public UEditorSubsystem
{
	GENERATED_BODY()

public:

	// Called when we want to check the current scene.
	UFUNCTION(BlueprintCallable, Category = "Tree Compositor")
	void CheckSceneActors();
};
