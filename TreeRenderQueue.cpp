//The header files i have created
#include "TreeRenderQueue.h"
#include "TreeImageCompositor.h"
//Unreal editor files
#include "Editor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Components/StaticMeshComponent.h"
//Utility headers
#include "Misc/Paths.h"
#include "Misc/FrameRate.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
//This for the level sequence
#include "LevelSequence.h"
//For movie render queue
#include "MoviePipelineQueueSubsystem.h"
#include "MoviePipelineQueue.h"

#include "MoviePipelinePIEExecutor.h"
#include "MoviePipelinePrimaryConfig.h"
#include "MoviePipelineOutputSetting.h"
#include "MoviePipelineDeferredPasses.h"
#include "MoviePipelineImageSequenceOutput.h"
#include "MoviePipelineAntiAliasingSetting.h"
#include "MoviePipelineConsoleVariableSetting.h"

//These are constants used in the program
namespace TreeRenderSettings
{
    //constexpr basically just labels this as a constant that wont change in runtime
    //The width and height of the outputed picture
    static constexpr int32 Width = 854;
    static constexpr int32 Height = 480;
    //higher spatial sampling = more time + reduces visual noise/blurriness
    static constexpr int32 SpatialSamples = 1;
    //higher temporal sampling = more motion blur and smooth movement + more time
    static constexpr int32 TemporalSamples = 1;
    //gives unreal time to warm up
    static constexpr int32 WarmUpFrames = 0;

    //Path for the Unreal level sequence
    static const TCHAR* SequencePath =
        TEXT("/Game/TreeCompositor/LS_TreeCompositor_V9.LS_TreeCompositor_V9");
    //CineCameraActor finder. These dont actually contain the actor but are the names to search for it
    static const TCHAR* CameraName = TEXT("CineCameraActor");
    //Tree Actor finder. Looks for an actor with name SM_HP_Tree (can be changed to find another actor)
    static const TCHAR* TreeName = TEXT("SM_HP_Tree");
    //The plane under the tree that catches the shadow
    static const TCHAR* PlaneName = TEXT("Plane");
    //HDRI backdrop that everything is on
    static const TCHAR* HDRIName = TEXT("HDRIBackdrop");
        
    // the three passes, first one is just the HDRI background, second one is just the tree and third is just the shadow, these will be combined
    static const TCHAR* Pass1 = TEXT("Pass1_BG");
    static const TCHAR* Pass2 = TEXT("Pass2_TreeAlpha");
    static const TCHAR* Pass3 = TEXT("Pass3_ShadowPlane");
    static const TCHAR* FinalName = TEXT("Tree_Fused_V9.png");
}

namespace TreeRenderPrivate
{
    //All five things arent rendered at the same time. this tells you which state the render process is in
    enum class ERenderStage : uint8
    {
        Idle,
        Background,
        Tree,
        Shadow,
        Compositing
    };
    //Stores various info such as if the actor is origianlly hidden, casting a shadow or has a mesh component
    struct FActorSnapshot
    {
        TWeakObjectPtr<AActor> Actor;

        bool bHiddenInGame = false;
        bool bHiddenInEditor = false;
        bool bCastHiddenShadow = false;
        bool bHasMeshComponent = false;
    };
    //Stores info the compositor needs
    struct FRenderState
    {
        //remembers the stage the compositor is at
        ERenderStage Stage = ERenderStage::Idle;
        //Stores level sequence so it knows which to use
        TWeakObjectPtr<ULevelSequence> Sequence;
        //Stores the world being used which is the one currently open
        TWeakObjectPtr<UWorld> World;
        //Stores the actors being used which were searched for above
        TWeakObjectPtr<AActor> Camera;
        TWeakObjectPtr<AActor> Tree;
        TWeakObjectPtr<AActor> Plane;
        TWeakObjectPtr<AActor> HDRI;
        //Remembers the original setting for each snapshot
        FActorSnapshot CameraSnapshot;
        FActorSnapshot TreeSnapshot;
        FActorSnapshot PlaneSnapshot;
        FActorSnapshot HDRISnapshot;
        //Executer responsible for starting the movie rendering job. nullptr means that no executer currently assigned
        UMoviePipelinePIEExecutor* ActiveExecutor = nullptr;
        //stores the output folder
        FString OutputFolder;
        //on or off switch
        bool bRunning = false;
        double TotalStartTime = 0.0;
    };
    
    static FRenderState State;
    //Log function for printing warnings to the log. All it takes in is the string wanted to be generated
    // outputs "[TREE COMPOSITOR] "string" "
    static void Log(const FString& Message)
    {
        UE_LOG( //Actual UE log function takes many inputs
            LogTemp,
            Warning, //How unreal categorizes the log message
            TEXT("[TREE COMPOSITOR] %s"),
            *Message
        );
    }

    //function that searches the world for specific actors. takes in  the world and the actor name being searched for
    static AActor* FindActor(UWorld* World, const FString& SearchName) { //AActor* points to an actor "*" lets us know that
        if (!World) //checks if the world exists, if not then it points to nothing
        {
            return nullptr; //Null pointer
        }

        for (TActorIterator<AActor> It(World); It; ++It) //TActorIterator basically iterates through all actors in a world
        {   //It(world) starts the iterator at a specified world
            //It is like the i in pyhton i guess
            //++It tells it to add one to the iterator
            AActor* Actor = *It; //stores current actor being pointed it at

            if (Actor &&
                Actor->GetActorLabel().Contains( //checks to see if the actor and the actor label match the actor label (ignores case)
                    SearchName,
                    ESearchCase::IgnoreCase))
            {
                return Actor; //return that actor if yes then if not return nullptr
            }
        }

        return nullptr;
    }

    static FActorSnapshot CaptureActor(AActor* Actor) //fills in the FActorSnapshot in for a given actor
    {
        FActorSnapshot Snapshot; //Creates an instance of FActorSnapshot

        if (!Actor) //Makes sure that the given actor doesn't point to nullptr
        {
            return Snapshot;
        }

        Snapshot.Actor = Actor; //Stores the given actor in the snapshot

        Snapshot.bHiddenInGame = Actor->IsHidden();  //Asks whether the actor is hidden or not and stores it in the snapshot
        //checks to see if the actor is hidden in the editor and stores it
        Snapshot.bHiddenInEditor =Actor->IsTemporarilyHiddenInEditor(false);
        // searches for a specific mesh component 
        UStaticMeshComponent* Mesh =Actor->FindComponentByClass<UStaticMeshComponent>();

        if (Mesh) //if static mesh was found (like my tree)
        {
            Snapshot.bHasMeshComponent = true; //store has mesh as true in snapshot
            Snapshot.bCastHiddenShadow = Mesh->bCastHiddenShadow; //stores whether or not the mesh casts a shadow
        }

        return Snapshot;
    }

    //Basically changes an actors visibility
    static void SetActorVisible(AActor* Actor, bool bVisible, bool bCastHiddenShadow = false){
        if (!Actor) // null check
        {
            return;
        }
        //changes the visibility in game. if visible turn invisible and vice versa
        Actor->SetActorHiddenInGame(!bVisible); 
        //changes the visibility in editor. if visible turn invisible and vice versa
        Actor->SetIsTemporarilyHiddenInEditor(!bVisible);
        //searches for the mesh component
        UStaticMeshComponent* Mesh = Actor->FindComponentByClass<UStaticMeshComponent>();

        if (Mesh) //if found then change the shadow behavior based on given input, if no input set it to false
        {
            Mesh->SetCastHiddenShadow(bCastHiddenShadow);
        }
    }
    //Restores an actor to its original snapshot
    static void RestoreActor(const FActorSnapshot& Snapshot)//saved snapshot
    {
        AActor* Actor = Snapshot.Actor.Get(); //retrieves the actor
        //null check
        if (!Actor)
        {
            return;
        }
        //from here on just reverts every setting back to it's orignal setting
        Actor->SetActorHiddenInGame(
            Snapshot.bHiddenInGame
        );

        Actor->SetIsTemporarilyHiddenInEditor(
            Snapshot.bHiddenInEditor
        );

        if (Snapshot.bHasMeshComponent)
        {
            UStaticMeshComponent* Mesh =
                Actor->FindComponentByClass<UStaticMeshComponent>();

            if (Mesh)
            {
                Mesh->SetCastHiddenShadow(
                    Snapshot.bCastHiddenShadow
                );
            }
        }
    }

    //Restores the scene using our restore actor. makes sure to restore the tree, camera, plane and HDRI
    static void RestoreScene()
    {
        Log(TEXT("Restoring original scene settings.")); //Log function from earlier

        RestoreActor(State.CameraSnapshot); //CineCamerActor
        RestoreActor(State.TreeSnapshot); //Static Mesh Tree
        RestoreActor(State.PlaneSnapshot); //Basic Plane
        RestoreActor(State.HDRISnapshot); //HDRI
    }
    
    //this searches the output folder for png matching a certain prefix and returns full file path
    static FString FindRenderedFile(const FString& Prefix)
    {
        TArray<FString> Files; //Creates an unreal dynamic array

        const FString SearchPattern =
            FPaths::Combine( // this creates the search path
                State.OutputFolder, //output folder + the prefix then +*.png
                Prefix + TEXT("*.png") //star is a wild card and accepts anything after the prefix as long as it ends in .png
            );

        IFileManager::Get().FindFiles( //this finds the files using unreal's file manager, it then populates the Files array
            Files, // an array where the file names are stored
            *SearchPattern, // gets the search pattern
            true, //inlcudes files
            false // doesnt include directories
        );

        if (Files.IsEmpty()) //checks if files array is empty
        {
            return FString(); //returns empty string
        }

        Files.Sort(); //sorts files alphabetically

        return FPaths::Combine( //returns file path
            State.OutputFolder,
            Files[0]
        );
    }
    //This deletes old files with a certain prefix. this is good if the folder has files from a previous run that have the same name
    static void DeleteOldPassFiles(const FString& Prefix)
    {
        TArray<FString> Files; //initializes an unreal dynamic array

        const FString SearchPattern = //creates the search pattern
            FPaths::Combine( //combines: output folder+prefix+*.png
                State.OutputFolder,
                Prefix + TEXT("*.png") //star once again is a wildcard
            );

        IFileManager::Get().FindFiles( //finds the matching files and adds it to files
            Files,
            *SearchPattern,
            true,
            false
        );

        for (const FString& File : Files) //iterate over all the files in files array
        {
            const FString FullPath = //creates the full file path
                FPaths::Combine(State.OutputFolder, File);

            IFileManager::Get().Delete(*FullPath); //deletes the file ath that path
        }
    }

    //This function is called to wrap up after successfully rendering and compositing the images
    //calculates logs and time taken, restores original scene, resets render state variables, prints completion message
    static void Finish()
    {
        Log(FString::Printf( // uses log function to print total time
            TEXT("TOTAL PIPELINE TIME: %.2f seconds"),
            FPlatformTime::Seconds() - State.TotalStartTime //current time in unreal - start time of compositing
        ));
        RestoreScene(); //restore scene function from before

        State.ActiveExecutor = nullptr; //clears the stored executer which was responsible for running the job
        State.Stage = ERenderStage::Idle; //resets the stage back to idle
        State.bRunning = false; //is not running anymore
        //output text to indicate success
        Log(TEXT("===================================="));
        Log(TEXT("TREE COMPOSITOR: FINISHED"));
        Log(TEXT("===================================="));
    }
    //handles potential failure
    static void Fail(const FString& Message)
    {
        UE_LOG( //simialir to our log function before but using error instead of a warning
            LogTemp,
            Error,
            TEXT("[TREE COMPOSITOR] FAILED: %s"),
            *Message
        );

        RestoreScene(); //restores scene

        if (State.ActiveExecutor) // checks whether the current executer is assigned
        {
            if (State.ActiveExecutor->IsRooted()) // basically asking if this executer is safe from garbage collection
            {
                State.ActiveExecutor->RemoveFromRoot(); // if it is then remove its safety
            }

            State.ActiveExecutor = nullptr; //set it to nullptr
        }

        State.Stage = ERenderStage::Idle; // stage returns back to idle
        State.bRunning = false; // it is not running anymore
    }

    // a forward function declaration to let a compiler know that start pass exists before it is officially declared
    static void StartPass( //this is what it takes in
        ERenderStage Stage, // current stage
        const FString& Prefix, // prefix for the file
        bool bHDRIVisible, //determines whether HDRI should be visible
        bool bPlaneVisible,  //determines whether plane should be visible
        bool bTreeVisible,  //determines whether tree should be visible
        bool bTreeCastsHiddenShadow  //determines whether tree mesh should cast shadows
    );
    
    //Manages the entire rendering process because the three passes arent rendered all at once
    static void OnPassFinished(UMoviePipelineExecutorBase* Executor, bool bSuccess){ // pointer to the executer that just finished, and if it was successful
        if (Executor == State.ActiveExecutor) //checks to see if the executer given is the same one stored as the active one
        {
            if (State.ActiveExecutor->IsRooted()) // if it is, check if it is safe from garbage collection
            {
                State.ActiveExecutor->RemoveFromRoot(); //remove safety
            }

            State.ActiveExecutor = nullptr; //set active executer to null since this one is done
        }

        if (!State.bRunning) // checks if the compositor is not running
        {
            return; //don't run this function if it is
        }

        if (!bSuccess) //checks to see if was not successful
        {
            Fail(TEXT("Movie Render Queue reported a failed render.")); //if it was unsuccessful call fail function from earlier
            return;
        }

        Log(TEXT("Render pass completed successfully.")); //uses the log function to indicate it was successful

        switch (State.Stage) //checks the current stage and acts accordingly (switch allows to choose different execution paths)
        {
        case ERenderStage::Background: //if stage is background being rendered

            Log(TEXT("Starting Pass 2: Tree Alpha.")); //next pass is starting

            StartPass( // start the pass for pass 2
                ERenderStage::Tree, //change stage
                TreeRenderSettings::Pass2,
                false, //background should not be visible
                false, //plane hidden
                true, //tree is visible
                false //shadows should not be cast
            );

            break; //break out of switch case (because it would run the next one)


        case ERenderStage::Tree: //if the stage is tree

            Log(TEXT("Starting Pass 3: Shadow Plane.")); //starting the third stage

            StartPass( //start pass, only plane and shadow should be visible
                ERenderStage::Shadow,
                TreeRenderSettings::Pass3,
                false,
                true,
                false,
                true
            );

            break;


        case ERenderStage::Shadow: //is the stage on the last stage which is the shadow stage
        {
            Log(TEXT("All three rendering passes completed.")); //log that all passes were done

            State.Stage = ERenderStage::Compositing; //enter the compositing stage

            RestoreScene(); //restore the scene to normal
            
            //finds all the past pngs created from the three passes
            const FString BackgroundPath =
                FindRenderedFile(TreeRenderSettings::Pass1);

            const FString TreePath =
                FindRenderedFile(TreeRenderSettings::Pass2);

            const FString ShadowPath =
                FindRenderedFile(TreeRenderSettings::Pass3);
            //checks to see if any of the file paths were empty
            if (BackgroundPath.IsEmpty() ||
                TreePath.IsEmpty() ||
                ShadowPath.IsEmpty())
            {// if one was empty then return a fail 
                Fail(TEXT("One or more intermediate PNG files are missing."));
                return;
            }
            // set the final path string
            const FString FinalPath =
                FPaths::Combine( //combines the output folder+ the final name of the composite png
                    State.OutputFolder,
                    TreeRenderSettings::FinalName
                );
            //log to indicate start of final compositing
            Log(TEXT("Starting final image compositing."));
            //checks if the composite was success 
            const bool bCompositeSuccess =
                FTreeImageCompositor::CompositeImages(
                    BackgroundPath,
                    TreePath,
                    ShadowPath,
                    FinalPath
                );
            //if it was not a success then return a fail from our function
            if (!bCompositeSuccess)
            {
                Fail(TEXT("Image compositing failed."));
                return;
            }
            //final log to let us know the composit was created and where it was outputted
            Log(TEXT("===================================="));
            Log(TEXT("SUCCESS! FINAL COMPOSITE CREATED."));
            Log(FString::Printf(
                TEXT("Output: %s"),
                *FinalPath
            ));
            Log(TEXT("===================================="));
            //call our finish function to wrap everything up
            Finish();
            //break out the function
            break;
        }
        //default if somehow none of the cases are true and the stages were messed up
        default:

            Fail(TEXT("Unexpected render stage."));

            break;
        }
    }
    //Starts the render
    static void StartPass(ERenderStage Stage, const FString& Prefix, bool bHDRIVisible, bool bPlaneVisible, bool bTreeVisible, bool bTreeCastsHiddenShadow)
    {
        if (!State.bRunning) //checks to see if the state is not running
        {
            return; //if the state is not running then return 
        }

        State.Stage = Stage; //changes the stored stage to the stage we are starting to run

        Log(FString::Printf( //uses our log function to indicate preparation for rendering
            TEXT("Preparing %s"),
            *Prefix
        ));
        //uses our SetActorVisible function to set our three actor's visibility based on given boolean
        SetActorVisible(
            State.HDRI.Get(), //.get gets the actual actor pointer since state.HDRI is a weak pointer
            bHDRIVisible
        );

        SetActorVisible(
            State.Plane.Get(),
            bPlaneVisible
        );

        SetActorVisible(
            State.Tree.Get(),
            bTreeVisible,
            bTreeCastsHiddenShadow  //this takes in the shadow now for the tree
        );
        
        DeleteOldPassFiles(Prefix); //delete the old files in the folder with the given prefix
        
        UMoviePipelineQueueSubsystem* QueueSubsystem = //getting the movie render queue subsystem
            GEditor->GetEditorSubsystem< //global UE pointer to give access to the editor
                UMoviePipelineQueueSubsystem>(); //subsystem for movie render queue that is retrieved and stored

        if (!QueueSubsystem) //if the queue subsystem is nullptr then return a fail message
        {
            Fail(TEXT("Movie Render Queue subsystem unavailable."));
            return;
        }

        UMoviePipelineQueue* Queue = //contains queue of render jobs
            QueueSubsystem->GetQueue(); //gets the queue that the subsystem was managing

        if (!Queue) //another check to see if queue is not nullptr if it is then return a fail
        {
            Fail(TEXT("Could not access Movie Render Queue."));
            return;
        }

        Queue->DeleteAllJobs(); //deletes all render jobs in the queue not the png files
        
        UMoviePipelineExecutorJob* Job =
            Queue->AllocateNewJob( //adds a new render job in the queue
                UMoviePipelineExecutorJob::StaticClass() //retrieves class information for UMoviePipelineExecutorJob which is the specified job type
            );

        if (!Job) //checks if the job was created correctly
        {
            Fail(TEXT("Could not create render job."));
            return;
        }

        Job->JobName = Prefix; // assigns the prefix as the job name (e.x.: Pass1_BG)

        Job->SetSequence( //sets the level sequence to use
            FSoftObjectPath(State.Sequence.Get()) //creates a soft object path for it to reference it
        );

        Job->Map = FSoftObjectPath(State.World.Get()); //tells us which unreal world to render

        
        UMoviePipelinePrimaryConfig* Config = //a collection of instructions that tell unreal how to render
            Job->GetConfiguration(); //retrieves config of current job

        if (!Config) // null check
        {
            Fail(TEXT("Could not access render configuration."));
            return;
        }
        
        UMoviePipelineOutputSetting* Output = //getting/creating an output setting
            Cast<UMoviePipelineOutputSetting>( //casts the object pointer to the specific type we want, null if fails
                Config->FindOrAddSettingByClass( //searches configuration for a specific setting or adds it if it doesnt exist
                    UMoviePipelineOutputSetting::StaticClass(), //looking for the output settings
                    false,
                    false
                )
            );

        if (!Output) //null check
        {
            Fail(TEXT("Could not create output settings."));
            return;
        }

        Output->OutputDirectory.Path = State.OutputFolder; //Where to save the outputted images

        Output->OutputResolution = //determines output resolution of the png based on our constants before
            FIntPoint(
                TreeRenderSettings::Width,
                TreeRenderSettings::Height
            );

        Output->FileNameFormat = Prefix; //sets the file name

        Output->bOverrideExistingOutput = true; // movie render queue overrides existing output files

        Output->bUseCustomFrameRate = true; //use a custom frame rate instead of the default

        Output->OutputFrameRate = FFrameRate(24, 1); //Sets the frame rate to 24/1 FPS

        //anti aliasing is a render technique that smooths out renders
        UMoviePipelineAntiAliasingSetting* AA = //retrieving the antialiasing settings or creating it if doesnt exists
            Cast<UMoviePipelineAntiAliasingSetting>(
                Config->FindOrAddSettingByClass(
                    UMoviePipelineAntiAliasingSetting::StaticClass(),
                    false,
                    false
                )
            );

        if (!AA) //null check
        {
            Fail(TEXT("Could not create anti-aliasing settings."));
            return;
        }

        AA->bOverrideAntiAliasing = true; //overrides existing anti aliasing settings with ours

        AA->AntiAliasingMethod = EAntiAliasingMethod::AAM_None;  //defines the anti aliasing method being used which is no standard mode being used

        AA->SpatialSampleCount = //number of spacial samples talked about before
            TreeRenderSettings::SpatialSamples;

        AA->TemporalSampleCount = //number of temporal samples talked about before
            TreeRenderSettings::TemporalSamples;

        AA->EngineWarmUpCount = //number of warm up frames for unreal talked about before
            TreeRenderSettings::WarmUpFrames;

        // Deferred rendering is the rendering technique of separating scene info and lighting
        UMoviePipelineDeferredPassBase* Deferred = //retrieving deferred rendering settings from config or creating it
            Cast<UMoviePipelineDeferredPassBase>(
                Config->FindOrAddSettingByClass(
                    UMoviePipelineDeferredPassBase::StaticClass(),
                    false,
                    false
                )
            );

        if (!Deferred) //null check
        {
            Fail(TEXT("Could not create deferred rendering pass."));
            return;
        }

        Deferred->bAccumulatorIncludesAlpha = //alpha channel stores transperancy of image
            (Stage != ERenderStage::Background); //asks if the current stage is not the background stage
        

        if (Stage != ERenderStage::Background) //asks again if current stage is not background stage
        { //console variables are controls different aspects of the engine
            UMoviePipelineConsoleVariableSetting* CVars = //retrieves console variable settings and creates it if it doesnt exist
                Cast<UMoviePipelineConsoleVariableSetting>(
                    Config->FindOrAddSettingByClass(
                        UMoviePipelineConsoleVariableSetting::StaticClass(),
                        false,
                        false
                    )
                );

            if (!CVars) //null check 
            {
                Fail(TEXT("Could not create console variable settings."));
                return;
            }

            CVars->AddOrUpdateConsoleVariable(//adds or updates a current variable in movie render queue
                TEXT("r.PostProcessing.PropagateAlpha"), //console variable being updated
                1.0f //value being assigned
            );
        }

        UMoviePipelineImageSequenceOutput_PNG* PNG =
            Cast<UMoviePipelineImageSequenceOutput_PNG>( //retrieves png settings or adds them 
                Config->FindOrAddSettingByClass(
                    UMoviePipelineImageSequenceOutput_PNG::StaticClass(),
                    false,
                    false
                )
            );

        if (!PNG) //null check
        {
            Fail(TEXT("Could not create PNG output settings."));
            return;
        }


        UMoviePipelinePIEExecutor* Executor = //declares a pointer called executer (PIE is play in editor)
            NewObject<UMoviePipelinePIEExecutor>( //unreal function that creates a new object
                GetTransientPackage() //retrieves the transient package that will serve as the outer for our newly created executor
            );

        if (!Executor) //null check
        {
            Fail(TEXT("Could not create PIE executor."));
            return;
        }

        Executor->AddToRoot(); //saves from garbage collection

        State.ActiveExecutor = Executor; //changes the active executer to the one we made

        Executor->OnExecutorFinished().AddStatic( //when executer is finished  it calls onpassfinished
            &OnPassFinished
        );
        

        Log(FString::Printf( //logs to inform us that render is launching
            TEXT("Launching render: %s"),
            *Prefix
        ));

        QueueSubsystem->RenderQueueWithExecutorInstance( //tells the queue subsystem to execute jobs currently stored with our executer
            Executor
        );
    }

}


void FTreeRenderQueue::StartCompositeRender()
{
    using namespace TreeRenderPrivate; //allows access more directly to TreeRenderPrivate memebers

    if (State.bRunning) //checks if the compositor is running
    {
        Log(TEXT("A compositor render is already running."));
        return;
    }

    if (!GEditor) //Checks if the editor is there
    {
        UE_LOG(LogTemp, Error,
            TEXT("TREE COMPOSITOR: Editor unavailable."));
        return;
    }

    UWorld* World = //finds out current editor world
        GEditor->GetEditorWorldContext().World();

    if (!World) //checks if world is nulptr
    {
        UE_LOG(LogTemp, Error,
            TEXT("TREE COMPOSITOR: Editor world unavailable."));
        return;
    }

    
    ULevelSequence* Sequence = //finds a specific level sequence
        LoadObject<ULevelSequence>(
            nullptr,
            TreeRenderSettings::SequencePath
        );

    if (!Sequence) //null check
    {
        UE_LOG(LogTemp, Error,
            TEXT("TREE COMPOSITOR: Level Sequence missing."));
        return;
    }
    

    AActor* Camera = //finds camera actor using our previous function
        FindActor(World, TreeRenderSettings::CameraName);

    AActor* Tree = //finds tree actor using our previous function
        FindActor(World, TreeRenderSettings::TreeName);

    AActor* Plane = //finds plane actor using our previous function
        FindActor(World, TreeRenderSettings::PlaneName);

    AActor* HDRI = //finds HDRI actor using our previous function
        FindActor(World, TreeRenderSettings::HDRIName);


    if (!Camera || !Tree || !Plane || !HDRI) //if it cant find either one of those actors return an error
    {
        UE_LOG(LogTemp, Error,
            TEXT("TREE COMPOSITOR: One or more required actors are missing."));
        return;
    }
    
    State = FRenderState(); //resets the render state by assigning it a fresh FRenderState with default values

    State.bRunning = true; //sets it to running
    State.TotalStartTime = FPlatformTime::Seconds(); //gets the current time and saves it as the start time

    State.World = World; //saves the current world as world
    State.Sequence = Sequence; //saves current sequeunce
    //saves current actors
    State.Camera = Camera;
    State.Tree = Tree;
    State.Plane = Plane;
    State.HDRI = HDRI;


    // Capture original scene settings
    State.CameraSnapshot = CaptureActor(Camera);
    State.TreeSnapshot = CaptureActor(Tree);
    State.PlaneSnapshot = CaptureActor(Plane);
    State.HDRISnapshot = CaptureActor(HDRI);
    
    State.OutputFolder = //initializes the output folder path and name
        FPaths::Combine(
            FPaths::ProjectSavedDir(),
            TEXT("TreeComposite_V9")
        );

    IFileManager::Get().MakeDirectory( //makes a directory 
        *State.OutputFolder,
        true
    );

    //logs to indicate start of function
    Log(TEXT("===================================="));
    Log(TEXT("STARTING TREE COMPOSITOR V9"));
    Log(TEXT("===================================="));

    Log(TEXT("All required scene actors found."));

    StartPass( 
        ERenderStage::Background,
        TreeRenderSettings::Pass1,
        true,
        false,
        false,
        false
    );
}


void FTreeRenderQueue::StartTestRender() //test function that prints a warning directing the user to use the full compositor render instead
{
    UE_LOG(
        LogTemp,
        Warning,
        TEXT("TREE COMPOSITOR: Use TreeCompositor.Render for the full pipeline.")
    );
}
