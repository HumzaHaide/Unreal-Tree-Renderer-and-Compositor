
#pragma once

#include "CoreMinimal.h"

class FTreeRenderQueue
{
public:

	// Runs the complete three-pass compositor.
	static void StartCompositeRender();

	// Existing single-pass test, retained for debugging.
	static void StartTestRender();
};
