#pragma once

#include "CoreMinimal.h"

class FTreeImageCompositor
{
public:

	// Combines the background, tree and shadow images.
	static bool CompositeImages(
		const FString& BackgroundPath,
		const FString& TreePath,
		const FString& ShadowPath,
		const FString& OutputPath
	);
};