// Copyright 2025 Jacob Kostenick, All rights reserved.
#include "MagicMergeStyle.h"
#include "Styling/SlateStyleRegistry.h"
#include "Interfaces/IPluginManager.h"
#include "SlateOptMacros.h"

TSharedPtr<FSlateStyleSet> FMagicMergeStyle::Style = nullptr;
TSharedPtr<ISlateStyle> FMagicMergeStyle::Get() { return Style; }

void FMagicMergeStyle::Shutdown()
{
	if (Style.IsValid())
	{
		FSlateStyleRegistry::UnRegisterSlateStyle(*Style.Get());
		ensure(Style.IsUnique());
		Style.Reset();
	}
}

FName FMagicMergeStyle::GetStyleSetName()
{
	static FName StyleSetName(TEXT("MagicMergeStyle"));
	return StyleSetName;
}

#define MM_IMAGE_BRUSH( RelativePath, ... ) FSlateImageBrush( Style->RootToContentDir( RelativePath, TEXT(".png") ), __VA_ARGS__ )
#define MM_IMAGE_BRUSH_SVG( RelativePath, ... ) FSlateVectorImageBrush(Style->RootToContentDir(RelativePath, TEXT(".svg")), __VA_ARGS__)
#define MM_BOX_BRUSH( RelativePath, ... ) FSlateBoxBrush( Style->RootToContentDir( RelativePath, TEXT(".png") ), __VA_ARGS__ )
#define MM_BORDER_BRUSH( RelativePath, ... ) FSlateBorderBrush( Style->RootToContentDir( RelativePath, TEXT(".png") ), __VA_ARGS__ )
#define MM_TTF_FONT( RelativePath, ... ) FSlateFontInfo( Style->RootToContentDir( RelativePath, TEXT(".ttf") ), __VA_ARGS__ )
#define MM_OTF_FONT( RelativePath, ... ) FSlateFontInfo( Style->RootToContentDir( RelativePath, TEXT(".otf") ), __VA_ARGS__ )

const FVector2D Icon16x16(16.0f, 16.0f);
const FVector2D Icon20x20(20.0f, 20.0f);
const FVector2D Icon40x40(40.0f, 40.0f);
const FVector2D Icon128x128(128.f, 128.f);
const FVector2D Icon120(120.0f, 120.0f);

BEGIN_SLATE_FUNCTION_BUILD_OPTIMIZATION

void FMagicMergeStyle::Initialize()
{
	if (Style.IsValid())
	{
		return;
	}

	Style = MakeShareable(new FSlateStyleSet(GetStyleSetName()));
	Style->SetContentRoot(IPluginManager::Get().FindPlugin("MagicMerge")->GetBaseDir() / TEXT("Resources"));
	
	Style->Set("ClassThumbnail.MagicMergeMorphData", new MM_IMAGE_BRUSH(TEXT("Icon128"), Icon128x128));
	Style->Set("ClassThumbnail.MagicMergeMeshMergePreset", new MM_IMAGE_BRUSH(TEXT("Icon128"), Icon128x128));
	FSlateStyleRegistry::RegisterSlateStyle(*Style.Get());
}

END_SLATE_FUNCTION_BUILD_OPTIMIZATION

#undef MM_IMAGE_BRUSH
#undef MM_BOX_BRUSH
#undef MM_BORDER_BRUSH
#undef MM_TTF_FONT
#undef MM_OTF_FONT
