#include "SavingChild.h"
#include "Engine/Engine.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/GameUserSettings.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/ConfigCacheIni.h"
#include "Rendering/SlateRenderer.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
enum EOption
{
    Resolution, Display, FrameCap, VSync, Scale, View, Textures, Shadows,
    AA, Effects, Post, AO, Mirrors, Bloom, UIAA, Torch, OptionCount
};
constexpr TCHAR Section[] = TEXT("SavingChild.Graphics");
const TCHAR* Labels[] = { TEXT("Resolution"), TEXT("Display mode"), TEXT("Frame-rate cap"),
    TEXT("VSync"), TEXT("Render scale"), TEXT("View distance"), TEXT("Textures"), TEXT("Shadows"),
    TEXT("Anti-aliasing"), TEXT("Effects"), TEXT("Post processing"), TEXT("Ambient occlusion"),
    TEXT("Mirror quality"), TEXT("Bloom"), TEXT("UI anti-aliasing"), TEXT("Torch intensity") };
const TCHAR* TorchLabels[] = {TEXT("Standard"), TEXT("Bright"), TEXT("High"), TEXT("Maximum")};
const TArray<int32> Caps = {0,30,60,90,120,144,165,240};
const TArray<int32> Scales = {50,60,70,80,90,100};
const TCHAR* Quality[] = {TEXT("Low"), TEXT("Medium"), TEXT("High"), TEXT("Epic"), TEXT("Cinematic")};
const TCHAR* Modes[] = {TEXT("Fullscreen"), TEXT("Borderless"), TEXT("Windowed")};
const TCHAR* Methods[] = {TEXT("Off"), TEXT("FXAA"), TEXT("TAA"), TEXT("TSR")};
const TCHAR* Reflections[] = {TEXT("Off"), TEXT("Standard"), TEXT("High")};
const int32 AAMethods[] = {0,1,2,4};

bool IsQuality(int32 Option)
{
    return Option == View || Option == Textures || Option == Shadows || Option == Effects || Option == Post;
}

void SetRendererOption(const TCHAR* Name, int32 Value)
{
    if (IConsoleVariable* Setting = IConsoleManager::Get().FindConsoleVariable(Name))
        Setting->Set(Value, ECVF_SetByGameOverride);
}
}

void ASavingChildPlayerController::LoadGraphics()
{
    auto* Settings = GEngine->GetGameUserSettings();
    GraphicsResolutions.Reset();
    UKismetSystemLibrary::GetSupportedFullscreenResolutions(GraphicsResolutions);
    GraphicsResolutions.AddUnique(FIntPoint(1280,720));
    GraphicsResolutions.AddUnique(FIntPoint(1920,1080));
    GraphicsResolutions.AddUnique(Settings->GetScreenResolution());
    GraphicsResolutions.RemoveAll([](FIntPoint Size) { return Size.X < 800 || Size.Y < 600; });
    GraphicsResolutions.Sort([](FIntPoint A, FIntPoint B) { return A.X == B.X ? A.Y < B.Y : A.X < B.X; });
    float Normalized, Percent, Minimum, Maximum;
    Settings->GetResolutionScaleInformationEx(Normalized, Percent, Minimum, Maximum);
    auto Closest = [](const TArray<int32>& Choices, float Value)
    {
        int32 Index = 0;
        for (int32 I = 1; I < Choices.Num(); ++I)
            if (FMath::Abs(Choices[I] - Value) < FMath::Abs(Choices[Index] - Value)) Index = I;
        return Index;
    };
    GraphicsValues = {FMath::Max(0, GraphicsResolutions.IndexOfByKey(Settings->GetScreenResolution())),
        int32(Settings->GetFullscreenMode()), Closest(Caps, Settings->GetFrameRateLimit()),
        Settings->IsVSyncEnabled(), Closest(Scales, Percent), Settings->GetViewDistanceQuality(),
        Settings->GetTextureQuality(), Settings->GetShadowQuality(), 2, Settings->GetVisualEffectQuality(),
        Settings->GetPostProcessingQuality(), 1, 1, 1, 1, 0};
    for (int32 Option : {AA, AO, Mirrors, Bloom, UIAA, Torch})
    {
        GConfig->GetInt(Section, Labels[Option], GraphicsValues[Option], GGameUserSettingsIni);
        const int32 Max = Option == Torch ? ASavingChildCharacter::TorchIntensityLevels - 1 : Option == AA ? 3 : Option == Mirrors ? 2 : 1;
        GraphicsValues[Option] = FMath::Clamp(GraphicsValues[Option], 0, Max);
    }
    SavedGraphicsValues = GraphicsValues;
    ApplyGraphicsRendererOptions();
}

void ASavingChildPlayerController::ApplyGraphicsRendererOptions()
{
    SetRendererOption(TEXT("r.AntiAliasingMethod"), AAMethods[GraphicsValues[AA]]);
    SetRendererOption(TEXT("r.AmbientOcclusionLevels"), GraphicsValues[AO] ? -1 : 0);
    SetRendererOption(TEXT("r.AmbientOcclusionMaxQuality"), GraphicsValues[AO] ? 100 : 0);
    SetRendererOption(TEXT("r.ReflectionMethod"), GraphicsValues[Mirrors] ? 2 : 0);
    SetRendererOption(TEXT("r.SSR.Quality"), GraphicsValues[Mirrors] == 2 ? 4 : GraphicsValues[Mirrors] == 1 ? 2 : 0);
    SetRendererOption(TEXT("r.DefaultFeature.Bloom"), GraphicsValues[Bloom]);
    SetRendererOption(TEXT("r.BloomQuality"), GraphicsValues[Bloom] ? 4 : 0);
    SetRendererOption(TEXT("Slate.EnableFontAntiAliasing"), GraphicsValues[UIAA]);
    if (FSlateApplication::IsInitialized())
    {
        if (auto* Renderer = FSlateApplication::Get().GetRenderer())
            Renderer->FlushFontCache(TEXT("Saving Child graphics settings"));
    }
}

void ASavingChildPlayerController::ApplyGraphics()
{
    auto* Settings = GEngine->GetGameUserSettings();
    if (GraphicsValues[Display] != EWindowMode::WindowedFullscreen)
        Settings->SetScreenResolution(GraphicsResolutions[GraphicsValues[Resolution]]);
    Settings->SetFullscreenMode(EWindowMode::Type(GraphicsValues[Display]));
    Settings->SetFrameRateLimit(Caps[GraphicsValues[FrameCap]]);
    Settings->SetVSyncEnabled(GraphicsValues[VSync] != 0);
    Settings->SetResolutionScaleValueEx(Scales[GraphicsValues[Scale]]);
    Settings->SetViewDistanceQuality(GraphicsValues[View]);
    Settings->SetTextureQuality(GraphicsValues[Textures]);
    Settings->SetShadowQuality(GraphicsValues[Shadows]);
    Settings->SetAntiAliasingQuality(GraphicsValues[AA] ? 3 : 0);
    Settings->SetVisualEffectQuality(GraphicsValues[Effects]);
    Settings->SetPostProcessingQuality(GraphicsValues[Post]);
    Settings->ApplySettings(false);
    Settings->ConfirmVideoMode();
    Settings->SaveSettings();
    for (int32 Option : {AA, AO, Mirrors, Bloom, UIAA, Torch})
        GConfig->SetInt(Section, Labels[Option], GraphicsValues[Option], GGameUserSettingsIni);
    GConfig->Flush(false, GGameUserSettingsIni);
    if (auto* PlayerPawn = Cast<ASavingChildCharacter>(GetPawn()))
        PlayerPawn->SetTorchIntensity(GraphicsValues[Torch]);
    SavedGraphicsValues = GraphicsValues;
    ApplyGraphicsRendererOptions();
}

FReply ASavingChildPlayerController::OpenGraphics()
{
    LoadGraphics();
    MenuPages->SetActiveWidgetIndex(2);
    FocusMenu(MenuPages);
    return FReply::Handled();
}

TSharedRef<SWidget> ASavingChildPlayerController::BuildGraphicsPage()
{
    const auto Page = SNew(SVerticalBox);
    const auto Presets = SNew(SHorizontalBox);
    for (int32 Level = 0; Level < 4; ++Level)
    {
        Presets->AddSlot().FillWidth(1).Padding(2)
        [
            SNew(SButton).HAlign(HAlign_Center).ContentPadding(7)
            .Text(FText::FromString(Quality[Level]))
            .OnClicked_Lambda([this, Level]
            {
                for (int32 Option : {View, Textures, Shadows, Effects, Post}) GraphicsValues[Option] = Level;
                GraphicsValues[Scale] = Level + 2;
                GraphicsValues[AA] = Level == 0 ? 1 : 2;
                GraphicsValues[AO] = Level > 0;
                GraphicsValues[Mirrors] = Level >= 2 ? 2 : Level;
                GraphicsValues[Bloom] = Level > 0;
                GraphicsValues[UIAA] = 1;
                return FReply::Handled();
            })
        ];
    }
    const auto Rows = SNew(SHorizontalBox);
    for (int32 Column = 0; Column < 2; ++Column)
    {
        const auto Options = SNew(SVerticalBox);
        Rows->AddSlot().FillWidth(1).Padding(3)[Options];
        for (int32 Option = Column == 0 ? 0 : AA; Option < (Column == 0 ? AA : OptionCount); ++Option)
        {
            Options->AddSlot().AutoHeight().Padding(0, 2)
            [
                SNew(SButton).ContentPadding(FMargin(9,7))
                .IsEnabled_Lambda([this, Option]{ return Option != Resolution || GraphicsValues[Display] != 1; })
                .Text_Lambda([this, Option]
                {
                    const int32 Index = GraphicsValues[Option];
                    FString Value;
                    if (Option == Resolution)
                    {
                        const FIntPoint Size = GraphicsValues[Display] == 1 ?
                            GEngine->GetGameUserSettings()->GetDesktopResolution() : GraphicsResolutions[Index];
                        Value = FString::Printf(TEXT("%d x %d"), Size.X, Size.Y);
                    }
                    else if (Option == Display) Value = Modes[Index];
                    else if (Option == FrameCap) Value = Index == 0 ? TEXT("Unlimited") : FString::Printf(TEXT("%d FPS"), Caps[Index]);
                    else if (Option == Scale) Value = FString::Printf(TEXT("%d%%"), Scales[Index]);
                    else if (Option == AA) Value = Methods[Index];
                    else if (Option == Torch) Value = TorchLabels[Index];
                    else if (Option == Mirrors) Value = Reflections[Index];
                    else if (IsQuality(Option)) Value = Quality[FMath::Clamp(Index, 0, 4)];
                    else Value = Index ? TEXT("On") : TEXT("Off");
                    return FText::FromString(FString::Printf(TEXT("%s   %s"), Labels[Option], *Value));
                })
                .OnClicked_Lambda([this, Option]
                {
                    int32 Count = 2;
                    if (Option == Resolution) Count = GraphicsResolutions.Num();
                    else if (Option == FrameCap) Count = Caps.Num();
                    else if (Option == Scale) Count = Scales.Num();
                    else if (Option == Display || Option == Mirrors) Count = 3;
                    else if (Option == Torch) Count = ASavingChildCharacter::TorchIntensityLevels;
                    else if (Option == AA || IsQuality(Option)) Count = 4;
                    GraphicsValues[Option] = (GraphicsValues[Option]+1) % Count;
                    return FReply::Handled();
                })
            ];
        }
    }

    const auto Actions = SNew(SHorizontalBox);
    Actions->AddSlot().FillWidth(1).Padding(2)
    [ SNew(SButton).Text(FText::FromString(TEXT("Back"))).OnClicked_Lambda([this]
        { GraphicsValues = SavedGraphicsValues; return OpenSettings(); }) ];
    Actions->AddSlot().FillWidth(1).Padding(2)
    [ SNew(SButton).Text(FText::FromString(TEXT("Discard changes")))
        .IsEnabled_Lambda([this]{ return GraphicsValues != SavedGraphicsValues; })
        .OnClicked_Lambda([this]{ GraphicsValues = SavedGraphicsValues; return FReply::Handled(); }) ];
    Actions->AddSlot().FillWidth(1).Padding(2)
    [ SNew(SButton).Text(FText::FromString(TEXT("Apply")))
        .IsEnabled_Lambda([this]{ return GraphicsValues != SavedGraphicsValues; })
        .OnClicked_Lambda([this]{ ApplyGraphics(); return FReply::Handled(); }) ];

    Page->AddSlot().AutoHeight().Padding(3,0,3,10)
    [ SNew(STextBlock).Text(FText::FromString(TEXT("Graphics"))).Font(FCoreStyle::GetDefaultFontStyle("Bold", 24)) ];
    Page->AddSlot().AutoHeight()[Presets];
    Page->AddSlot().AutoHeight().Padding(0,8)[Rows];
    Page->AddSlot().AutoHeight()[Actions];
    return SNew(SScrollBox) + SScrollBox::Slot()[Page];
}

