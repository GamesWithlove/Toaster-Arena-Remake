// Copyright 2025 Jacob Kostenick, All rights reserved.
#include "MagicSectionMergerCustomization.h"
#include "DetailLayoutBuilder.h"
#include "DetailWidgetRow.h"
#include "MagicSectionMergeLibrary.h"
#include "SPositiveActionButton.h"
#include "Editor/PropertyEditor/Private/SDetailsView.h"
#include "IDetailChildrenBuilder.h"
#include "IDetailDragDropHandler.h"
#include "IPropertyTypeCustomization.h"

#define LOCTEXT_NAMESPACE "SectionMerging_Customization"

class FNoDragDropHandler : public IDetailDragDropHandler
{
	public:
		FNoDragDropHandler()
		{
		}

		virtual TOptional<EItemDropZone> CanAcceptDrop(const FDragDropEvent& DragDropEvent, EItemDropZone DropZone) const override
		{
			return TOptional<EItemDropZone>();
		}

		virtual bool AcceptDrop(const FDragDropEvent& DragDropEvent, EItemDropZone DropZone) const override
		{
			return false;
		}

		virtual TSharedPtr<FDragDropOperation> CreateDragDropOperation() const override
		{
			return nullptr;
		}
};

class IPropertyHandle;

class FMyDetailArrayBuilder : public FDetailArrayBuilder
{
	public:
		TSharedRef<IPropertyHandle> MyBaseProperty;

		DECLARE_DELEGATE_RetVal(bool, FCanAdd);
		FCanAdd CanAdd;
		DECLARE_DELEGATE_RetVal(FReply, FHandleAdd);
		FHandleAdd HandleAdd;

		FText ItemTypeName;

		FMyDetailArrayBuilder
		(
			TSharedRef<IPropertyHandle> InBaseProperty
			, FCanAdd InCandAdd
			, FHandleAdd InAddFunc
			, FText InItemTypeName
		): FDetailArrayBuilder(InBaseProperty, false, false, false), MyBaseProperty(InBaseProperty), CanAdd(InCandAdd), HandleAdd(InAddFunc), ItemTypeName(InItemTypeName)
		{
		}

		bool CanAddNew() const
		{
			if (CanAdd.IsBound())
			{
				return CanAdd.Execute();
			}
			return false;
		}

		FReply AddNew() const
		{
			if (HandleAdd.IsBound())
			{
				return HandleAdd.Execute();
			}
			return FReply::Handled();
		}

		void HandleClearAll() const
		{
			if (MyBaseProperty->IsValidHandle())
			{
				MyBaseProperty->AsArray()->EmptyArray();
			}
		}

		virtual void GenerateHeaderRowContent(FDetailWidgetRow& NodeRow) override
		{
			TSharedPtr<SHorizontalBox> ContentHorizontalBox;
			SAssignNew(ContentHorizontalBox, SHorizontalBox);
			ContentHorizontalBox->AddSlot().AutoWidth()
			[
				SNew(SBox)
				.HAlign(HAlign_Left)
				[
					SNew(SPositiveActionButton)
					.Text(FText::Format(LOCTEXT("AddItem", "Add {0}"), ItemTypeName))
					.IsEnabled_Raw(this, &FMyDetailArrayBuilder::CanAddNew)
					.OnClicked(FOnClicked::CreateRaw(this, &FMyDetailArrayBuilder::AddNew))
					.ToolTipText(FText::Format(LOCTEXT("AddItem", "Add {0}"), ItemTypeName))
				]
			];
			ContentHorizontalBox->AddSlot().AutoWidth()
			[
				PropertyCustomizationHelpers::MakeDeleteButton
				(
					FSimpleDelegate::CreateRaw(this, &FMyDetailArrayBuilder::HandleClearAll)
					, FText::Format(LOCTEXT("DeleteAll", "Delete All {0}s"), ItemTypeName)
				)
			];

			NodeRow
				.ShouldAutoExpand(true)
				.DragDropHandler(MakeShared<FNoDragDropHandler>())
				.FilterString(MyBaseProperty->GetPropertyDisplayName())
				.NameContent()
				[
					MyBaseProperty->CreatePropertyNameWidget()
				]
				.ValueContent()
				[
					ContentHorizontalBox.ToSharedRef()
				];
		}
};

template <typename MergeObjectType, typename LodConfigObjectType>
class FMagicMergeLodMergeConfigCustomizationBase : public IPropertyTypeCustomization
{
	protected:
		int32 LodConfigIndex = INDEX_NONE;
		TWeakObjectPtr<LodConfigObjectType> LodConfigOwner = nullptr;
		TArray<TSharedPtr<FString>> SectionOpts;
		TSharedPtr<SComboBox<TSharedPtr<FString>>> ComboBox;

	public:
		DECLARE_DELEGATE_OneParam(FOnSectionAdded, int32)
		FOnSectionAdded OnSectionAdded;

		static TSharedRef<SWidget> GenerateCommonSectionElementWidget(TSharedRef<IPropertyHandle> PropertyHandle, int32 ArrayIndex, TSharedPtr<FMagicMergeLodMergeConfigCustomizationBase> Customizer)
		{
			if(!Customizer || !Customizer.IsValid()) return SNullWidget::NullWidget;
			
			return SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.HAlign(HAlign_Fill)
				.VAlign(VAlign_Center)
				.Padding(4.0f, 1.0f, 0.0f, 1.0f)
				[
					SAssignNew(Customizer->ComboBox, SComboBox<TSharedPtr<FString>>)
					.OptionsSource(&Customizer->SectionOpts)
					.OnGenerateWidget(Customizer.Get(), &FMagicMergeLodMergeConfigCustomizationBase::OnGenerateWidgeSectionNameList)
					.OnSelectionChanged(Customizer.Get(), &FMagicMergeLodMergeConfigCustomizationBase::OnSelectionChanged, PropertyHandle, ArrayIndex)
					.Content()
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot()
						.HAlign(HAlign_Fill)
						.VAlign(VAlign_Center)
						[
							SNew(STextBlock)
							.Text(Customizer.Get(), &FMagicMergeLodMergeConfigCustomizationBase::GetSelectedText, PropertyHandle, ArrayIndex)
							.MinDesiredWidth(150.f)
						]
					]
				]
				+ SHorizontalBox::Slot()
				[
					PropertyCustomizationHelpers::MakeDeleteButton
					(
						FSimpleDelegate::CreateRaw(Customizer.Get(), &FMagicMergeLodMergeConfigCustomizationBase::HandleRemoveSection, ArrayIndex)
						, LOCTEXT("RemoveSection", "Remove Section")
					)
				];
		}

		FMagicMergeLodMergeConfigCustomizationBase(const FOnSectionAdded& InOnSectionAdded): OnSectionAdded(InOnSectionAdded)
		{
		}

		// IDetailCustomization interface
		virtual void CustomizeHeader(TSharedRef<IPropertyHandle> PropertyHandle, FDetailWidgetRow& HeaderRow, IPropertyTypeCustomizationUtils& CustomizationUtils) override
		{
			const TSharedPtr<IPropertyHandle> KeyHandle = PropertyHandle->GetKeyHandle();
			if(!KeyHandle || !KeyHandle->IsValidHandle() || !KeyHandle.IsValid()) return;
			FString KeyStr;
			KeyHandle->GetValue(KeyStr);
			this->LodConfigIndex = FCString::Atoi(*KeyStr);
			HeaderRow.ShouldAutoExpand(true);
			HeaderRow.ForceAutoExpansion = true;
		}

		FSlateFontInfo Font;

		virtual void CustomizeChildren(TSharedRef<IPropertyHandle> PropertyHandle, IDetailChildrenBuilder& ChildBuilder, IPropertyTypeCustomizationUtils& CustomizationUtils) override
		{
			this->Font = CustomizationUtils.GetRegularFont();
			const TSharedPtr<IPropertyHandle> KeyHandle = PropertyHandle->GetKeyHandle();

			if(!KeyHandle || !KeyHandle->IsValidHandle() || !KeyHandle.IsValid()) return;

			FString KeyStr;
			KeyHandle->GetValue(KeyStr);
			this->LodConfigIndex = FCString::Atoi(*KeyStr);

			const TSharedPtr<IPropertyHandle> SectionsProp = PropertyHandle->GetChildHandle(GET_MEMBER_NAME_CHECKED(UMagicMergeBakedMaterialsLodMergeConfig, Sections));

			if (!SectionsProp || !SectionsProp->IsValidHandle() || !SectionsProp.IsValid()) return;

			if (LodConfigIndex < 0) return;

			TArray<UObject*> Outers;
			PropertyHandle->GetOuterObjects(Outers);
			for (UObject* Outer : Outers)
			{
				if (Outer && Outer->IsA(MergeObjectType::StaticClass()))
				{
					if(!CastChecked<MergeObjectType>(Outer)->LodMergeConfigs.Contains(FString::FromInt(LodConfigIndex)))
					{
						return;
					}
					LodConfigOwner = CastChecked<MergeObjectType>(Outer)->LodMergeConfigs.FindChecked(FString::FromInt(LodConfigIndex));
				}
			}

			SectionsProp->SetOnChildPropertyValueChangedWithData(TDelegate<void(const FPropertyChangedEvent&)>::CreateSP(this, &FMagicMergeLodMergeConfigCustomizationBase::OnSectionsChildPropChanged));
			SectionsProp->SetOnPropertyValueChangedWithData(TDelegate<void(const FPropertyChangedEvent&)>::CreateSP(this, &FMagicMergeLodMergeConfigCustomizationBase::OnSectionPropChanged));

			const TSharedRef<FMyDetailArrayBuilder> PropertyBuilder = MakeShared<FMyDetailArrayBuilder>
			(
				SectionsProp.ToSharedRef()
				, FMyDetailArrayBuilder::FCanAdd::CreateSP(SharedThis(this), &FMagicMergeLodMergeConfigCustomizationBase::CanAddSection)
				, FMyDetailArrayBuilder::FHandleAdd::CreateSP(SharedThis(this), &FMagicMergeLodMergeConfigCustomizationBase::HandleAddSection)
				, LOCTEXT("Section", "Section")
			);
			PropertyBuilder->OnGenerateArrayElementWidget(FOnGenerateArrayElementWidget::CreateSP(this, &FMagicMergeLodMergeConfigCustomizationBase::GenerateSectionElementWidget));
			ChildBuilder.AddCustomBuilder(PropertyBuilder);
		}

	protected:
		virtual void TryValidateSections(const FPropertyChangedEvent& PropertyChangedEvent) const
		{
			checkf(0, TEXT("Should be overriden"));
		}

		virtual void OnSelectionChanged(TSharedPtr<FString> NewName, ESelectInfo::Type SelectInfo, TSharedRef<IPropertyHandle> PropertyHandle, int32 ArrayIndex)
		{
			checkf(0, TEXT("Should be overriden"));
		}

		virtual FReply HandleAddSection()
		{
			checkf(0, TEXT("Should be overriden"));
			return FReply::Handled();
		}

		virtual FText GetSelectedText(TSharedRef<IPropertyHandle> PropertyHandle, int32 ArrayIndex) const
		{
			checkf(0, TEXT("Should be overriden"));
			return FText::GetEmpty();
		}


		void OnSectionsChildPropChanged(const FPropertyChangedEvent& PropertyChangedEvent) const
		{
			TryValidateSections(PropertyChangedEvent);
		}

		void OnSectionPropChanged(const FPropertyChangedEvent& PropertyChangedEvent) const
		{
			TryValidateSections(PropertyChangedEvent);
		}

		virtual void GenerateSectionElementWidget(TSharedRef<IPropertyHandle> PropertyHandle, int32 ArrayIndex, IDetailChildrenBuilder& ChildrenBuilder)
		{
			ChildrenBuilder.AddProperty(PropertyHandle)
				.ShowPropertyButtons(false)
				.CustomWidget()
				.ShouldAutoExpand(true)
				.DragDropHandler(MakeShared<FNoDragDropHandler>())
				.OverrideResetToDefault(FResetToDefaultOverride::Hide())
				.NameContent()
				[
					SNew(STextBlock).Text(LOCTEXT("SectionName", "Section Name:")).Font(this->Font)
				]
				.ValueContent()
				[
					GenerateCommonSectionElementWidget(PropertyHandle, ArrayIndex, SharedThis(this))
				];

			UpdateOptionsSource();
		}


		bool CanAddSection() const
		{
			if (LodConfigOwner.IsValid())
			{
				const TArray<FString> Available = this->LodConfigOwner->GetMaterialSectionOptionsForLod();
				return Available.Num() > 0;
			}
			return false;
		}


		void HandleRemoveSection(int32 ArrayIndex) const
		{
			if (this->LodConfigOwner.IsValid() && this->LodConfigOwner->Sections.IsValidIndex(ArrayIndex))
			{
				this->LodConfigOwner->Sections.RemoveAt(ArrayIndex);
			}
		}

		void UpdateOptionsSource()
		{
			this->SectionOpts.Empty();
			if (LodConfigOwner.IsValid())
			{
				TArray<FString> Opts = LodConfigOwner->GetMaterialSectionOptionsForLod();
				for (const FString Opt : Opts)
				{
					this->SectionOpts.Add(MakeShared<FString>(Opt));
				}
			}
		}

		TSharedRef<SWidget> OnGenerateWidgeSectionNameList(TSharedPtr<FString> SectionName) const
		{
			return SNew(STextBlock)
				.Text(FText::FromString(*SectionName.Get()));
		}
};

class FMagicMergeBakedMaterialsLodMergeConfigCustomization : public FMagicMergeLodMergeConfigCustomizationBase<UMagicMergeMeshSectionMergeOptions_BakedMaterials, UMagicMergeBakedMaterialsLodMergeConfig>
{
	public:
		FMagicMergeBakedMaterialsLodMergeConfigCustomization(const FOnSectionAdded& InOnSectionAdded): FMagicMergeLodMergeConfigCustomizationBase(InOnSectionAdded)
		{
		}

		virtual FText GetSelectedText(TSharedRef<IPropertyHandle> PropertyHandle, int32 ArrayIndex) const override
		{
			if (this->LodConfigOwner.IsValid() && this->LodConfigOwner->Sections.IsValidIndex(ArrayIndex))
			{
				return FText::FromString(this->LodConfigOwner->Sections[ArrayIndex]);
			}
			return FText::GetEmpty();
		}

		virtual void TryValidateSections(const FPropertyChangedEvent& PropertyChangedEvent) const override
		{
			// copy paste adds extra quotes and i have no idea why, hence this abomination
			if (this->LodConfigOwner.IsValid())
			{
				const TArray<FString> ValidSections = this->LodConfigOwner->GetMaterialSectionOptionsForLod(true);

				TArray<FString> ToRemove;
				for (int32 SecIdx = 0; SecIdx < this->LodConfigOwner->Sections.Num(); SecIdx++)
				{
					FString SecStr = this->LodConfigOwner->Sections[SecIdx];
					if (SecStr.IsEmpty()) continue;
					if (!ValidSections.Contains(SecStr))
					{
						FString PasteErrorFix = SecStr.TrimQuotes();
						if (ValidSections.Contains(PasteErrorFix) && !this->LodConfigOwner->Sections.Contains(PasteErrorFix))
						{
							this->LodConfigOwner->Sections[SecIdx] = PasteErrorFix;
						}
						else
						{
							ToRemove.Add(SecStr);
						}
					}
				}
				this->LodConfigOwner->Sections.RemoveAll([ToRemove](const FString& Str) { return ToRemove.Contains(Str); });
			}
		}

		virtual void OnSelectionChanged(TSharedPtr<FString> NewName, ESelectInfo::Type SelectInfo, TSharedRef<IPropertyHandle> PropertyHandle, int32 ArrayIndex) override
		{
			if (NewName.IsValid())
			{
				if (this->LodConfigOwner.IsValid())
				{
					if (this->LodConfigOwner->Sections.IsValidIndex(ArrayIndex))
					{
						this->LodConfigOwner->Sections[ArrayIndex] = *NewName.Get();
					}
				}
				UpdateOptionsSource();
			}
		}

		virtual FReply HandleAddSection() override
		{
			if (CanAddSection())
			{
				const TArray<FString> Available = this->LodConfigOwner->GetMaterialSectionOptionsForLod();
				this->LodConfigOwner->Sections.AddUnique(Available[0]);
				UpdateOptionsSource();
				OnSectionAdded.ExecuteIfBound(this->LodConfigIndex);
			}

			return FReply::Handled();
		}
};

class FMagicMergeTextureBinsLodMergeConfigCustomization : public FMagicMergeLodMergeConfigCustomizationBase<UMagicMergeMeshSectionMergeOptions_Textures, UMagicMergeTextureBinsLodMergeConfig>
{
	public:
		class FMagicMergeTextureArrayCustomBuilder : public IDetailCustomNodeBuilder, public TSharedFromThis<FMagicMergeTextureArrayCustomBuilder>
		{
			public:
				TSharedRef<IPropertyHandle> MyBaseProperty;
				TSharedPtr<FMagicMergeTextureBinsLodMergeConfigCustomization> Owner;
				uint32 SectionIndex;

				FMagicMergeTextureArrayCustomBuilder(TSharedRef<IPropertyHandle> InBaseProperty, TSharedPtr<FMagicMergeTextureBinsLodMergeConfigCustomization> InOwner, uint32 InSectionIndex): MyBaseProperty(InBaseProperty), Owner(InOwner), SectionIndex(InSectionIndex)
				{
				}

				virtual void GenerateHeaderRowContent(FDetailWidgetRow& NodeRow) override
				{
					const TSharedPtr<IPropertyHandle> SectionNameProp = MyBaseProperty->GetChildHandle(GET_MEMBER_NAME_CHECKED(FMagicMergeTextureArray, SectionName));

					if (!SectionNameProp || !SectionNameProp.IsValid() || !SectionNameProp->IsValidHandle() || !Owner || !Owner.IsValid()) return;

					NodeRow.NameContent()
					[
						SNew(STextBlock).Text(LOCTEXT("SectionName", "Section Name:")).Font(Owner->Font)
					]
					.ValueContent()
					[
						GenerateCommonSectionElementWidget(SectionNameProp.ToSharedRef(), SectionIndex, Owner)
					];
					Owner->UpdateOptionsSource();
				};

				virtual void GenerateChildContent(IDetailChildrenBuilder& ChildrenBuilder) override
				{
					const TSharedPtr<IPropertyHandle> TexturesArrProp = MyBaseProperty->GetChildHandle(GET_MEMBER_NAME_CHECKED(FMagicMergeTextureArray, Textures));
					if (!TexturesArrProp || !TexturesArrProp.IsValid() || !TexturesArrProp->IsValidHandle() || !Owner || !Owner.IsValid()) return;

					const TSharedRef<FMyDetailArrayBuilder> TextureArrayPropertyBuilder = MakeShared<FMyDetailArrayBuilder>
					(
						TexturesArrProp.ToSharedRef()
						, FMyDetailArrayBuilder::FCanAdd::CreateLambda([]() { return true; })
						, FMyDetailArrayBuilder::FHandleAdd::CreateRaw(Owner.Get(), &FMagicMergeTextureBinsLodMergeConfigCustomization::HandleAddTexture, SectionIndex)
						, LOCTEXT("Texture", "Texture")
					);
					TextureArrayPropertyBuilder->OnGenerateArrayElementWidget(FOnGenerateArrayElementWidget::CreateRaw(Owner.Get(), &FMagicMergeTextureBinsLodMergeConfigCustomization::GenerateTextureElementWidget));
					ChildrenBuilder.AddCustomBuilder(TextureArrayPropertyBuilder);
				}

				virtual bool InitiallyCollapsed() const override { return false; }

				virtual FName GetName() const override { return FName("FMagicMergeTextureArrayCustomBuilder"); }

				virtual TSharedPtr<IPropertyHandle> GetPropertyHandle() const override { return MyBaseProperty; }
		};

		FMagicMergeTextureBinsLodMergeConfigCustomization(const FOnSectionAdded& InOnSectionAdded): FMagicMergeLodMergeConfigCustomizationBase(InOnSectionAdded)
		{
		}

		virtual void GenerateSectionElementWidget(TSharedRef<IPropertyHandle> PropertyHandle, int32 ArrayIndex, IDetailChildrenBuilder& ChildrenBuilder) override
		{
			// intentionally not calling super func here
			// FMagicMergeLodMergeConfigCustomizationBase::GenerateSectionElementWidget(PropertyHandle, ArrayIndex, ChildrenBuilder);

			const TSharedRef<FMagicMergeTextureArrayCustomBuilder> TextureArrayObjBuilder = MakeShared<FMagicMergeTextureArrayCustomBuilder>(PropertyHandle, SharedThis(this), ArrayIndex);
			ChildrenBuilder.AddCustomBuilder(TextureArrayObjBuilder);
		}

		TSharedPtr<IPropertyUtilities> PropUtils;

		virtual void CustomizeChildren(TSharedRef<IPropertyHandle> PropertyHandle, IDetailChildrenBuilder& ChildBuilder, IPropertyTypeCustomizationUtils& CustomizationUtils) override
		{
			FMagicMergeLodMergeConfigCustomizationBase::CustomizeChildren(PropertyHandle, ChildBuilder, CustomizationUtils);
			this->PropUtils = CustomizationUtils.GetPropertyUtilities();
		}

		virtual FReply HandleAddTexture(uint32 SectionIdx)
		{
			if (this->LodConfigOwner->Sections.IsValidIndex(SectionIdx))
			{
				this->LodConfigOwner->Sections[SectionIdx].Textures.Add(nullptr);
			}
			return FReply::Handled();
		}

		void GenerateTextureElementWidget(TSharedRef<IPropertyHandle> PropertyHandle, int32 ArrayIndex, IDetailChildrenBuilder& ChildrenBuilder) const
		{
			ChildrenBuilder.AddProperty(PropertyHandle);
		}

		virtual FReply HandleAddSection() override
		{
			if (CanAddSection())
			{
				const TArray<FString> Available = this->LodConfigOwner->GetMaterialSectionOptionsForLod();
				FMagicMergeTextureArray& Sec = this->LodConfigOwner->Sections.AddDefaulted_GetRef();
				Sec.SectionName = Available[0];
				UpdateOptionsSource();
				OnSectionAdded.ExecuteIfBound(this->LodConfigIndex);
				if (this->PropUtils.IsValid())
				{
					this->PropUtils->ForceRefresh();
				}
			}

			return FReply::Handled();
		}

		virtual void OnSelectionChanged(TSharedPtr<FString> NewName, ESelectInfo::Type SelectInfo, TSharedRef<IPropertyHandle> PropertyHandle, int32 ArrayIndex) override
		{
			if (NewName.IsValid())
			{
				if (this->LodConfigOwner.IsValid())
				{
					if (this->LodConfigOwner->Sections.IsValidIndex(ArrayIndex))
					{
						this->LodConfigOwner->Sections[ArrayIndex].SectionName = *NewName.Get();
					}
				}
				UpdateOptionsSource();
			}
		}

		virtual void TryValidateSections(const FPropertyChangedEvent& PropertyChangedEvent) const override
		{
			// copy paste adds extra quotes and i have no idea why, hence this abomination
			if (this->LodConfigOwner.IsValid())
			{
				const TArray<FString> ValidSections = this->LodConfigOwner->GetMaterialSectionOptionsForLod(true);

				TArray<FString> ToRemove;
				for (int32 SecIdx = 0; SecIdx < this->LodConfigOwner->Sections.Num(); SecIdx++)
				{
					FString SecStr = this->LodConfigOwner->Sections[SecIdx].SectionName;
					if (SecStr.IsEmpty()) continue;
					if (!ValidSections.Contains(SecStr))
					{
						FString PasteErrorFix = SecStr.TrimQuotes();
						const bool bExists = this->LodConfigOwner->Sections.ContainsByPredicate([PasteErrorFix](const FMagicMergeTextureArray& Arr) { return Arr.SectionName == PasteErrorFix; });

						if (ValidSections.Contains(PasteErrorFix) && !bExists)
						{
							this->LodConfigOwner->Sections[SecIdx].SectionName = PasteErrorFix;
						}
						else
						{
							ToRemove.Add(SecStr);
						}
					}
				}
				this->LodConfigOwner->Sections.RemoveAll([ToRemove](const FMagicMergeTextureArray& Arr) { return ToRemove.Contains(Arr.SectionName); });
			}
		}

		virtual FText GetSelectedText(TSharedRef<IPropertyHandle> PropertyHandle, int32 ArrayIndex) const override
		{
			if (this->LodConfigOwner.IsValid() && this->LodConfigOwner->Sections.IsValidIndex(ArrayIndex))
			{
				return FText::FromString(this->LodConfigOwner->Sections[ArrayIndex].SectionName);
			}
			return FText::GetEmpty();
		}
};

//////////////////////////////////////////////////////////////////////////////////////////////////
///


void FMagicSectionMergeBakedMaterialsOptionsCustomization::OnSectionAdded(int32 LodConfigIndex) const
{
	TryExpandConfig(LodConfigIndex);
}

void FMagicSectionMergeBakedMaterialsOptionsCustomization::CustomizeDetails(IDetailLayoutBuilder& DetailBuilder)
{
	FMagicSectionMergerCustomizationBase::CustomizeDetails(DetailBuilder);

	DetailBuilder.RegisterInstancedCustomPropertyTypeLayout
	(
		UMagicMergeBakedMaterialsLodMergeConfig::StaticClass()->GetFName()
		, FOnGetPropertyTypeCustomizationInstance::CreateLambda
		(
			[this]()
			{
				return MakeShared<FMagicMergeBakedMaterialsLodMergeConfigCustomization>
				(
					FMagicMergeBakedMaterialsLodMergeConfigCustomization::FOnSectionAdded::CreateRaw(this, &FMagicSectionMergeBakedMaterialsOptionsCustomization::OnSectionAdded)
				);
			}
		)
	);

	const TSharedRef<IPropertyHandle> ConfigProperty = DetailBuilder.GetProperty(GET_MEMBER_NAME_CHECKED(UMagicMergeMeshSectionMergeOptions_BakedMaterials, LodMergeConfigs));
	ConfigProperty->AsMap()->SetOnNumElementsChanged(FSimpleDelegate::CreateSP(SharedThis(this), &FMagicSectionMergeBakedMaterialsOptionsCustomization::OnConfigChanged));
	DetailBuilder.EditDefaultProperty(ConfigProperty)->ShouldAutoExpand(true);
	// prevent adding or removing from default methods, u can still delete individual ones though. only add through my custom button
	DetailBuilder.EditDefaultProperty(ConfigProperty)->ShowPropertyButtons(false);
	DetailBuilder.EditDefaultProperty(ConfigProperty)->OverrideResetToDefault
	(
		FResetToDefaultOverride::Create
		(
			FIsResetToDefaultVisible::CreateSP(SharedThis(this), &FMagicSectionMergeBakedMaterialsOptionsCustomization::IsConfigResetToDefaultVisible)
			, FResetToDefaultHandler::CreateSP(SharedThis(this), &FMagicSectionMergeBakedMaterialsOptionsCustomization::OnConfigResetToDefault)
		)
	);

	FDetailWidgetRow& CustomRow = DetailBuilder.AddCustomRowToCategory(ConfigProperty, INVTEXT(""));

	CustomRow.NameContent()
		.HAlign(HAlign_Fill)
		[
			SNew(SBox)
			.HAlign(HAlign_Left)
			[
				SNew(STextBlock)
				.Font(IDetailLayoutBuilder::GetDetailFont())
				.Margin(FMargin(2.0f, 2.0f))
				.Text(LOCTEXT("LodIndex", "Lod Index"))
				.ToolTipText(LOCTEXT("LodIndex", "Lod Index"))
			]
		];
	CustomRow.ValueContent()
		.HAlign(HAlign_Fill)
		[
			SNew(SBox)
			.HAlign(HAlign_Left)
			[
				SNew(SPositiveActionButton)
				.Text(LOCTEXT("AddLod", "Add Lod Config"))
				.IsEnabled(this, &FMagicSectionMergeBakedMaterialsOptionsCustomization::CanAddLodConfig)
				.OnClicked(FOnClicked::CreateSP(SharedThis(this), &FMagicSectionMergeBakedMaterialsOptionsCustomization::HandleAddLodConfig))
				.ToolTipText(LOCTEXT("AddLod", "Add Lod Config"))
			]
		];

	CustomRow.ShouldAutoExpand(true);
	ConfigProperty->SetOnPropertyValueChanged(FSimpleDelegate::CreateSP(SharedThis(this), &FMagicSectionMergeBakedMaterialsOptionsCustomization::OnConfigChanged));
	ConfigProperty->SetOnChildPropertyValueChanged(FSimpleDelegate::CreateSP(SharedThis(this), &FMagicSectionMergeBakedMaterialsOptionsCustomization::OnConfigChanged));
	ConfigProperty->SetOnChildPropertyValueChanged(FSimpleDelegate::CreateSP(SharedThis(this), &FMagicSectionMergeBakedMaterialsOptionsCustomization::ForceRefresh));

	if (this->MainObject && this->MainObject->LodMergeConfigs.Num() == 1)
	{
		TryExpandConfig(0);
	}
}

/////////////////////////////////////////////////


void FMagicSectionMergeTextureBinsOptionsCustomization::OnSectionAdded(int32 LodConfigIndex) const
{
	TryExpandConfig(LodConfigIndex);
}

void FMagicSectionMergeTextureBinsOptionsCustomization::CustomizeDetails(IDetailLayoutBuilder& DetailBuilder)
{
	FMagicSectionMergerCustomizationBase::CustomizeDetails(DetailBuilder);
	DetailBuilder.RegisterInstancedCustomPropertyTypeLayout
	(
		UMagicMergeTextureBinsLodMergeConfig::StaticClass()->GetFName()
		, FOnGetPropertyTypeCustomizationInstance::CreateLambda
		(
			[this]()
			{
				return MakeShared<FMagicMergeTextureBinsLodMergeConfigCustomization>(FMagicMergeTextureBinsLodMergeConfigCustomization::FOnSectionAdded::CreateRaw(this, &FMagicSectionMergeTextureBinsOptionsCustomization::OnSectionAdded));
			}
		)
	);

	TSharedRef<IPropertyHandle> ConfigProperty = DetailBuilder.GetProperty(GET_MEMBER_NAME_CHECKED(UMagicMergeMeshSectionMergeOptions_Textures, LodMergeConfigs));
	ConfigProperty->AsMap()->SetOnNumElementsChanged(FSimpleDelegate::CreateSP(SharedThis(this), &FMagicSectionMergeTextureBinsOptionsCustomization::OnConfigChanged));
	ConfigProperty->SetOnChildPropertyValueChanged(FSimpleDelegate::CreateSP(SharedThis(this), &FMagicSectionMergeTextureBinsOptionsCustomization::ForceRefresh));
	
	DetailBuilder.EditDefaultProperty(ConfigProperty)->ShouldAutoExpand(true);
	// prevent adding or removing from default methods, u can still delete individual ones though. only add through my custom button
	DetailBuilder.EditDefaultProperty(ConfigProperty)->ShowPropertyButtons(false);

	DetailBuilder.EditDefaultProperty(ConfigProperty)->OverrideResetToDefault
	(
		FResetToDefaultOverride::Create
		(
			FIsResetToDefaultVisible::CreateSP(SharedThis(this), &FMagicSectionMergeTextureBinsOptionsCustomization::IsConfigResetToDefaultVisible)
			, FResetToDefaultHandler::CreateSP(SharedThis(this), &FMagicSectionMergeTextureBinsOptionsCustomization::OnConfigResetToDefault)
		)
	);

	FDetailWidgetRow& CustomRow = DetailBuilder.AddCustomRowToCategory(ConfigProperty, INVTEXT(""));

	CustomRow.NameContent()
		.HAlign(HAlign_Fill)
		[
			SNew(SBox)
			.HAlign(HAlign_Left)
			[
				SNew(STextBlock)
				.Font(IDetailLayoutBuilder::GetDetailFont())
				.Margin(FMargin(2.0f, 2.0f))
				.Text(LOCTEXT("LodIndex", "Lod Index"))
				.ToolTipText(LOCTEXT("LodIndex", "Lod Index"))
			]
		];
	CustomRow.ValueContent()
		.HAlign(HAlign_Fill)
		[
			SNew(SBox)
			.HAlign(HAlign_Left)
			[
				SNew(SPositiveActionButton)
				.Text(LOCTEXT("AddLod", "Add Lod Config"))
				.IsEnabled(this, &FMagicSectionMergeTextureBinsOptionsCustomization::CanAddLodConfig)
				.OnClicked(FOnClicked::CreateSP(SharedThis(this), &FMagicSectionMergeTextureBinsOptionsCustomization::HandleAddLodConfig))
				.ToolTipText(LOCTEXT("AddLod", "Add Lod Config"))
			]
		];

	CustomRow.ShouldAutoExpand(true);
	ConfigProperty->SetOnPropertyValueChanged(FSimpleDelegate::CreateSP(SharedThis(this), &FMagicSectionMergeTextureBinsOptionsCustomization::OnConfigChanged));
	ConfigProperty->SetOnChildPropertyValueChanged(FSimpleDelegate::CreateSP(SharedThis(this), &FMagicSectionMergeTextureBinsOptionsCustomization::OnConfigChanged));

	if (this->MainObject && this->MainObject->LodMergeConfigs.Num() == 1)
	{
		TryExpandConfig(0);
	}
}

void FMagicMergeUDIMBakeCustomization::CustomizeDetails(IDetailLayoutBuilder& DetailBuilder)
{
	const TSharedRef<IPropertyHandle> DuplicateProp = DetailBuilder.GetProperty(GET_MEMBER_NAME_CHECKED(UMagicMergeSectionMergeOptionsBase, bDuplicateMesh), UMagicMergeSectionMergeOptionsBase::StaticClass());
	DuplicateProp->MarkHiddenByCustomization();
}


#undef LOCTEXT_NAMESPACE
