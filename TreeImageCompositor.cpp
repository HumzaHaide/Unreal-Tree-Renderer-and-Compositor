
#include "TreeImageCompositor.h"

#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Modules/ModuleManager.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"

// image helper functions

namespace TreeImageCompositorPrivate
{
    
    //Load Png function extracts a png image and extracts its pixel data so the compositor can manipulate pixels
    static bool LoadPng( //function declaration returns a boolean
        const FString& FilePath, //path to png
        TArray<FColor>& OutPixels, //array that stores image pixel colors
        int32& OutWidth, //width of loaded image in pixels. & means it can modify the variables
        int32& OutHeight) //height of loaded image in pixels
    { //start of function
        //png is stored in a compressed format. stored as an array of unsigned ints, each element is a byte
        TArray<uint8> CompressedData; 

        //FFileHelper reads the contents of the file into an array, this checks if it exists (if readable)
        if (!FFileHelper::LoadFileToArray(CompressedData, *FilePath))
        {
            UE_LOG(LogTemp, Error, TEXT("Could not read PNG: %s"), *FilePath);
            return false;
        }
        //ImageWrapper module from unreal to encode or decode
        IImageWrapperModule& ImageWrapperModule =
            FModuleManager::LoadModuleChecked<IImageWrapperModule>(//this loads the correct Unreal Module
                TEXT("ImageWrapper"));

        //Creates a new ImageWrapper to interpret data as a png
        TSharedPtr<IImageWrapper> ImageWrapper =
            ImageWrapperModule.CreateImageWrapper(EImageFormat::PNG);

        if (!ImageWrapper.IsValid()) //checks to see if image wrapper was created correctly if not return an error
        {
            UE_LOG(LogTemp, Error, TEXT("Could not create PNG decoder."));
            return false;
        }
        //Decoding the image
        //once completed the image wrapper has recieved and interpreted image data but hasnt extracted pixel colors
        //basically we have the image but it has no color associated with it
        if (!ImageWrapper->SetCompressed( //passes given info to the image wrapper
            CompressedData.GetData(), //provides a pointer to first byte of the compressed data
            CompressedData.Num())) //total number of bytes
        {
            UE_LOG(LogTemp, Error, TEXT("Could not decode PNG: %s"), *FilePath);
            return false; //if the decoder fails then an error is given
        }
        //image is now decoded so we can get the height and width
        OutWidth = static_cast<int32>(ImageWrapper->GetWidth()); //retrieve image width
        OutHeight = static_cast<int32>(ImageWrapper->GetHeight()); //retrieve image height
        //calculates the total number of pixels by multiplying width by height
        const int64 PixelCount =
            static_cast<int64>(OutWidth) * OutHeight;
        //validates image dimensions making sure both width and height are greater than zero 
        //and total pixels doesnt go past max since color array is a 32 bit integer
        if (OutWidth <= 0 ||
            OutHeight <= 0 ||
            PixelCount > MAX_int32)
        {
            UE_LOG(LogTemp, Error, TEXT("Invalid PNG dimensions."));
            return false; //returns an error if invalid dimensions
        }
        // PNG is now compressed, now we get raw pixel data so each color can be manipulated
        TArray64<uint8> RawData; //initalizes an array for raw data
        // Getraw() performs extraction of the raw pixel data
        if (!ImageWrapper->GetRaw(
            ERGBFormat::BGRA, //memory layout of color channels for a single pixel: blue,green,red,alpha(transperancy)
            8, //each color channel uses a byte of memory
            RawData)) // the array where the data is written to
        {
            UE_LOG(LogTemp, Error, TEXT("Could not extract PNG pixels."));
            return false; //if failed then return error
        }
        // checking the data size to make sure it makes sense
        const int64 ExpectedSize = PixelCount * sizeof(FColor);// each pixel occupies four bytes

        if (RawData.Num() != ExpectedSize)
        {
            UE_LOG(LogTemp, Error, TEXT("Unexpected PNG pixel data size."));
            return false; //return error if the expected size is not correct
        }
        //Creates out pixles in which we store the pixel raw data in
        OutPixels.SetNumUninitialized(static_cast<int32>(PixelCount));

        FMemory::Memcpy( // creates in memory an array with the individual pizels of the image which is to be manipulated
            OutPixels.GetData(), //destination
            RawData.GetData(), //copies the raw pixel data
            ExpectedSize); //size

        //logs if everything succeeds with the image path and resolution
        UE_LOG(
            LogTemp,
            Display,
            TEXT("Loaded: %s (%d x %d)"),
            *FilePath,
            OutWidth,
            OutHeight);

        return true;
    }
    
    
    
    //Basically what these function do is goe through every pixel in the image and outs them into 256 different brightness buckets based on level of brightness
    //Then it makes a histogram to list those pixels from darkest to brightest and chooses a target position for example we may use the 90th percentile
    //We then divide by 255 for later use
    
    //Specifically this function gets a histogram with 256 buckets, goes through tthe buckets using the histogram and returns the target number
    static float GetHistogramValueAtRank(
        const uint64 Histogram[256], //These are the 256 buckets, each index is a brightness level
        uint64 Rank, //the target pixel position, mostly will be 90th percentile
        uint64 TotalPixels) //total amount of pixels in image
    {
        uint64 RunningTotal = 0; //counter that adds up how many pixels were counted as we go from bucket to bucket.

        for (int32 Value = 0; Value < 256; ++Value) //iterates through each bucket
        {
            RunningTotal += Histogram[Value]; //adds the current number of pixels in the current bucket to our count

            if (RunningTotal > Rank) //checks if we counted past our wanted target position
            {
                return static_cast<float>(Value) / 255.0f; //converts the target bucket index into a percentage because the compositor performs it calculation using values between 0 and 1
            }
        }

        return 1.0f; //default return value
    }


    // Recreates NumPy's default linear percentile interpolation.
    static float Get90thPercentile(
        const uint64 Histogram[256], //Takes the histogram as mentioned before
        uint64 TotalPixels) //total number of pixels in image
    {
        if (TotalPixels == 0) //checks for an empty histogram
        {
            return 1.0f; //default value
        }

        const double Position = //calculates position that corresponds to the 90th percentile (basically the pixel number in the 90th percentile)
            static_cast<double>(TotalPixels - 1) * 0.90;

        const uint64 LowerRank = //lower rank is rounding down since position can be a decimal for example if we have 89.5 this number is 89
            static_cast<uint64>(FMath::FloorToDouble(Position));

        const uint64 UpperRank = // upper rank is rounding up (90)
            static_cast<uint64>(FMath::CeilToDouble(Position));

        const float LowerValue = //the bucket value with the lower rank
            GetHistogramValueAtRank(
                Histogram, LowerRank, TotalPixels);

        const float UpperValue = //the bucket value with the upper rank
            GetHistogramValueAtRank(
                Histogram, UpperRank, TotalPixels);

        const float Fraction = //this calculates how far the positon is between the lower and upper rank. for example 89.5 is 0.5 from the lower rank
            static_cast<float>(Position - LowerRank);

        return FMath::Lerp(LowerValue, UpperValue, Fraction); //Performs linear interpolation to find the value between lower and upper using the fraction from earlier
    }


    //This saves png and returns a boolean to let the user know it succeeded
    static bool SavePng(
        const FString& FilePath, //location of where the final png is saved
        const TArray<FColor>& Pixels, //the array of the final colors
        int32 Width, //final width of image
        int32 Height) //final height of images (in pixels)
    {
        //Creates an image wrapper as described before but not for decoding, instead for encoding
        IImageWrapperModule& ImageWrapperModule =
            FModuleManager::LoadModuleChecked<IImageWrapperModule>(
                TEXT("ImageWrapper"));

        TSharedPtr<IImageWrapper> ImageWrapper =
            ImageWrapperModule.CreateImageWrapper(EImageFormat::PNG);
        // success check
        if (!ImageWrapper.IsValid())
        {
            UE_LOG(LogTemp, Error, TEXT("Could not create PNG encoder."));
            return false;
        }
        //Raw size of data, pixels.num refers to total number of pixels in array and size returns memory occupied by one pixel (4 bytes)
        const int64 RawSize =
            static_cast<int64>(Pixels.Num()) * sizeof(FColor);
        //
        if (!ImageWrapper->SetRaw(
            Pixels.GetData(), //pointer to first or raw pixel array
            RawSize, //raw size from before
            Width, //image width
            Height, //image height
            ERGBFormat::BGRA, //color channel format
            8, //each channel uses 8 bits
            Width * sizeof(FColor))) //specifies number off bytes one row of pixels, known as row stride
        {//failure check
            UE_LOG(LogTemp, Error, TEXT("Could not encode PNG pixels."));
            return false;
        }
        //returns the png data as array of bytes, 100 is the quality parameter
        TArray64<uint8> CompressedData =
            ImageWrapper->GetCompressed(100);

        if (CompressedData.IsEmpty()) //failure check to see if array is empty
        {
            UE_LOG(LogTemp, Error, TEXT("PNG compression failed."));
            return false;
        }

        // Ensure the output directory exists.
        const FString Directory =
            FPaths::GetPath(FilePath);
        
        //checks to see if the directory destination exists
        if (!IFileManager::Get().MakeDirectory(*Directory, true))
        {
            UE_LOG(LogTemp, Error, TEXT("Could not create output directory."));
            return false;
        }

        // the data cant be too big isnce the compressed data uses a bigger array
        if (CompressedData.Num() > MAX_int32)
        {
            UE_LOG(LogTemp, Error, TEXT("Output PNG is too large."));
            return false;
        }
        //the compressed data is converted to a standard byte array
        TArray<uint8> FileData;
        FileData.SetNumUninitialized(
            static_cast<int32>(CompressedData.Num()));
        
        FMemory::Memcpy(
            FileData.GetData(),
            CompressedData.GetData(),
            CompressedData.Num());
        // saves file to the path and does a check to make sure it worked
        if (!FFileHelper::SaveArrayToFile(FileData, *FilePath))
        {
            UE_LOG(LogTemp, Error, TEXT("Could not save final PNG."));
            return false;
        }

        return true;
    }
}


//main compositing function
//it takes three input images which were the passes created by the tree render queue
bool FTreeImageCompositor::CompositeImages(
    const FString& BackgroundPath, //path to background HDRI image
    const FString& TreePath, //path to tree Image
    const FString& ShadowPath, // path to shadow image
    const FString& OutputPath) //destination for final composited image
{   //logs to tell us the tree compositor is starting
    UE_LOG(LogTemp, Warning, TEXT("===================================="));
    UE_LOG(LogTemp, Warning, TEXT("TREE COMPOSITOR: STARTING COMPOSITING"));
    UE_LOG(LogTemp, Warning, TEXT("===================================="));

    // part 1 is loading the images using our loadpng function from earlier

    //creating a pixel array for our decoded pixel data
    TArray<FColor> BackgroundPixels; 
    TArray<FColor> TreePixels;
    TArray<FColor> ShadowPixels;

    //width and height of each image is stored
    int32 BackgroundWidth = 0; 
    int32 BackgroundHeight = 0;

    int32 TreeWidth = 0;
    int32 TreeHeight = 0;

    int32 ShadowWidth = 0;
    int32 ShadowHeight = 0;

    //allows the function to refer to load png directly
    using TreeImageCompositorPrivate::LoadPng;
    
    //calls the load png function and passes in first the bakcgorund information such as path, output pixel array, width and height of output
    if (!LoadPng(
        BackgroundPath,
        BackgroundPixels,
        BackgroundWidth,
        BackgroundHeight))
    {
        return false; // if loading fails
    }

    //same as before but for the tree
    if (!LoadPng(
        TreePath,
        TreePixels,
        TreeWidth,
        TreeHeight))
    {
        return false;
    }

    //same as before but for the shadow
    if (!LoadPng(
        ShadowPath,
        ShadowPixels,
        ShadowWidth,
        ShadowHeight))
    {
        return false;
    }

    //checking the image dimensions is part 2
    //this ensures that everything has the same dimensions in order to obtain matching data from certain pixel locations
    // for example if it wants the pixel index of the tree at the 100th index it should expect to retrieve the 100th index from the others as well
    if (BackgroundWidth != TreeWidth ||
        BackgroundWidth != ShadowWidth ||
        BackgroundHeight != TreeHeight ||
        BackgroundHeight != ShadowHeight)
    {
        UE_LOG( //error log if it fails
            LogTemp,
            Error,
            TEXT("All three images must have matching dimensions."));

        return false;
    }
    //stores common dimensions since all images have matching dimensions
    const int32 Width = BackgroundWidth;
    const int32 Height = BackgroundHeight;

    const int32 PixelCount = BackgroundPixels.Num();

    UE_LOG( // logs that all images successfully loaded
        LogTemp,
        Warning,
        TEXT("All images loaded: %d x %d"),
        Width,
        Height);


    //step 3 is about calculating the lit plane reference

    //initializing the histograms to record frequency of each rgb intensity value
    uint64 RedHistogram[256] = {};
    uint64 GreenHistogram[256] = {};
    uint64 BlueHistogram[256] = {};

    //initialize the plane pixel count which counts number of pixels belonging to the plane
    uint64 PlanePixelCount = 0;

    //iterates through every pixel on the shadow image ot find the plane since the plane is only on the shadow image
    for (int32 Index = 0; Index < PixelCount; ++Index)
    {
        const FColor& Pixel = ShadowPixels[Index];

        // This condition determines whether the pixel is opaque enough to be considered the plane
        //basically checking if alpha is greater than 127 (0=transparent, 255= opaque)
        if (Pixel.A > 127)
        { //adds the pixel RGB values to the histogram
            //for example if the pixel had RGB of 120,180,90 then it increases the number of red pixels with value of 120 in the histogram by one because one more is added
            RedHistogram[Pixel.R]++;
            GreenHistogram[Pixel.G]++;
            BlueHistogram[Pixel.B]++;

            //adds the pixel to the plane pixel count
            PlanePixelCount++;
        }
    }

    //these initialise lighting reference values which stores estimated lighting of each color channel
    float LitReferenceR = 1.0f;
    float LitReferenceG = 1.0f;
    float LitReferenceB = 1.0f;

    if (PlanePixelCount > 0) //is there any plane pixel?
    {
        //calculating the 90th percentile pixel of each histogram
        LitReferenceR =
            TreeImageCompositorPrivate::Get90thPercentile(
                RedHistogram, PlanePixelCount);

        LitReferenceG =
            TreeImageCompositorPrivate::Get90thPercentile(
                GreenHistogram, PlanePixelCount);

        LitReferenceB =
            TreeImageCompositorPrivate::Get90thPercentile(
                BlueHistogram, PlanePixelCount);

        //this saves the reference values. if it is lower than .001 then throw them out because it is too close to zero, and we divide by these numbers later
        LitReferenceR = FMath::Max(LitReferenceR, 1e-3f);
        LitReferenceG = FMath::Max(LitReferenceG, 1e-3f);
        LitReferenceB = FMath::Max(LitReferenceB, 1e-3f);
    }

    //Log of lit references
    UE_LOG(
        LogTemp,
        Warning,
        TEXT("Lit reference: R=%.4f G=%.4f B=%.4f"),
        LitReferenceR,
        LitReferenceG,
        LitReferenceB);


    //step 4 is preparing the final image

    //creates an emtpy array that will contain final image
    TArray<FColor> FinalPixels;

    //allocates enough memory to store final image's pixels
    FinalPixels.SetNumUninitialized(PixelCount);


    // step 5- where the compositing happens and sadow application

    //saves a constant that is just 1/255 so we calcultate it once and multiply each color channel to obtain the normalized representation since it has to be between 0 and 1.
    const float Inv255 = 1.0f / 255.0f;

    //process every pixel in the image, loops through and retrieves the corresponding pixels from each image
    for (int32 Index = 0; Index < PixelCount; ++Index)
    {
        const FColor& Background = BackgroundPixels[Index]; //use the same index which works since before we found out that all are the same size
        const FColor& Tree = TreePixels[Index];
        const FColor& Shadow = ShadowPixels[Index];

        // extract alpha values and normalize them
        const float TreeAlpha = Tree.A * Inv255; //how visible the tree is at current pixel
        const float PlaneAlpha = Shadow.A * Inv255; //how visible shadow is at current pixel

        //extracting and normalizing the RGB values for example if if RGB values are 200,100,50 then the normalized values are: 0.784,0.392,0.196
        const float TreeR = Tree.R * Inv255;
        const float TreeG = Tree.G * Inv255;
        const float TreeB = Tree.B * Inv255;

        const float BackgroundR = Background.R * Inv255;
        const float BackgroundG = Background.G * Inv255;
        const float BackgroundB = Background.B * Inv255;

        const float ShadowR = Shadow.R * Inv255;
        const float ShadowG = Shadow.G * Inv255;
        const float ShadowB = Shadow.B * Inv255;

        // comparing the RGB values of each shadow pixel with the reference lit values compared earlier, this gives us our shadow multiplier
        //for example if shadowR= 0.4, and litreference= 0.8 then the rawshadow = 0.5 which means it is darker. Lower means darker
        //clamped between 0 and 1
        float RawShadowR =
            FMath::Clamp(ShadowR / LitReferenceR, 0.0f, 1.0f);

        float RawShadowG =
            FMath::Clamp(ShadowG / LitReferenceG, 0.0f, 1.0f);

        float RawShadowB =
            FMath::Clamp(ShadowB / LitReferenceB, 0.0f, 1.0f);

        // small threshold that says if value is close to 1 then it is 1
        if (RawShadowR > 0.94f) RawShadowR = 1.0f;
        if (RawShadowG > 0.94f) RawShadowG = 1.0f;
        if (RawShadowB > 0.94f) RawShadowB = 1.0f;

        //calculates the shadow mask
        //plane alpha determines how strong the shadow info is applied, for example if it 1 then shadow mask = raw shadow and if it is zero than no darkening is applied
        const float ShadowMaskR =
            1.0f - PlaneAlpha * (1.0f - RawShadowR);

        const float ShadowMaskG =
            1.0f - PlaneAlpha * (1.0f - RawShadowG);

        const float ShadowMaskB =
            1.0f - PlaneAlpha * (1.0f - RawShadowB);

        //now we have the shadow masks we can apply it to the background to mask it
        const float BackgroundWithShadowR =
            BackgroundR * ShadowMaskR;

        const float BackgroundWithShadowG =
            BackgroundG * ShadowMaskG;

        const float BackgroundWithShadowB =
            BackgroundB * ShadowMaskB;

        //combining virtual tree with the shadowed background
        //uses standard alpha blending equation:
        //final = foreground (tree)  * Alpha (tree transparency) + background (background with shadow) * (1-Alpha)
        //if tree pixel is fully opaque then tree alpha = 1 and it uses only tree info (Final = tree)
        //if tree pixel is fully transparent (no tree) then tree alpha = 0 and final = background
        const float FinalR =
            TreeR * TreeAlpha +
            BackgroundWithShadowR * (1.0f - TreeAlpha);

        const float FinalG =
            TreeG * TreeAlpha +
            BackgroundWithShadowG * (1.0f - TreeAlpha);

        const float FinalB =
            TreeB * TreeAlpha +
            BackgroundWithShadowB * (1.0f - TreeAlpha);

        //cnverting back to 8 bit color values since we normalised everything to 0-1 range
        FinalPixels[Index] = FColor(
            FMath::RoundToInt(FMath::Clamp(FinalR, 0.0f, 1.0f) * 255.0f),
            FMath::RoundToInt(FMath::Clamp(FinalG, 0.0f, 1.0f) * 255.0f),
            FMath::RoundToInt(FMath::Clamp(FinalB, 0.0f, 1.0f) * 255.0f),
            255
        );
    }

    //finish log
    UE_LOG(
        LogTemp,
        Warning,
        TEXT("Shadow and tree compositing calculations complete."));


    //step 6 is to finally save the image and the final success log

    if (!TreeImageCompositorPrivate::SavePng(
        OutputPath,
        FinalPixels,
        Width,
        Height))
    {
        return false;
    }

    UE_LOG(LogTemp, Warning, TEXT("===================================="));
    UE_LOG(LogTemp, Warning, TEXT("TREE COMPOSITOR: SUCCESS!"));
    UE_LOG(LogTemp, Warning, TEXT("FINAL IMAGE: %s"), *OutputPath);
    UE_LOG(LogTemp, Warning, TEXT("===================================="));

    return true;
}
