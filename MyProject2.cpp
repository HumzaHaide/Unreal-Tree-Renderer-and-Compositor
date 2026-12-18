
#include "MyProject2.h"

#include "TreeRenderHelper.h"
#include "TreeRenderQueue.h"

#include "HAL/IConsoleManager.h"
#include "Editor.h"

static FAutoConsoleCommand* TreeSceneCheckCommand = nullptr;
static FAutoConsoleCommand* TreeCompositeCommand = nullptr;

static void RunTreeSceneCheck()
{
	if (GEditor == nullptr)
	{
		UE_LOG(LogTemp, Error,
			TEXT("TREE COMPOSITOR: Editor unavailable."));
		return;
	}

	UTreeRenderHelper* Helper =
		GEditor->GetEditorSubsystem<UTreeRenderHelper>();

	if (Helper == nullptr)
	{
		UE_LOG(LogTemp, Error,
			TEXT("TREE COMPOSITOR: Could not find TreeRenderHelper."));
		return;
	}

	Helper->CheckSceneActors();
}

static void RunTreeComposite()
{
	FTreeRenderQueue::StartCompositeRender();
}

void FMyProject2Module::StartupModule()
{
	UE_LOG(LogTemp, Warning,
		TEXT("TREE COMPOSITOR MODULE STARTED"));

	TreeSceneCheckCommand = new FAutoConsoleCommand(
		TEXT("TreeCompositor.CheckScene"),
		TEXT("Checks the required compositor actors."),
		FConsoleCommandDelegate::CreateStatic(&RunTreeSceneCheck)
	);

	TreeCompositeCommand = new FAutoConsoleCommand(
		TEXT("TreeCompositor.Render"),
		TEXT("Renders and composites the complete tree image."),
		FConsoleCommandDelegate::CreateStatic(&RunTreeComposite)
	);
}

void FMyProject2Module::ShutdownModule()
{
	UE_LOG(LogTemp, Warning,
		TEXT("TREE COMPOSITOR MODULE SHUTTING DOWN"));

	delete TreeSceneCheckCommand;
	TreeSceneCheckCommand = nullptr;

	delete TreeCompositeCommand;
	TreeCompositeCommand = nullptr;
}

IMPLEMENT_PRIMARY_GAME_MODULE(
	FMyProject2Module,
	MyProject2,
	"MyProject2"
);
