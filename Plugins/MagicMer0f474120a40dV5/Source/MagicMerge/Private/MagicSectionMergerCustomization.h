// Copyright 2025 Jacob Kostenick, All rights reserved.
#pragma once
#include "DetailLayoutBuilder.h"
#include "IDetailCustomization.h"
#include "IDetailsViewPrivate.h"
#include "MagicSectionMergeOptions.h"

template <typename MergeObjectType, typename LodConfigObjectType>
class FMagicSectionMergerCustomizationBase : public IDetailCustomization
{
	public:
		virtual void CustomizeDetails(IDetailLayoutBuilder& DetailBuilder) override
		{
			this->DetailsView = DetailBuilder.GetDetailsViewSharedPtr();
			DetailBuilder.GetObjectsBeingCustomized(ObjectsBeingCustomized);
			check(ObjectsBeingCustomized.Num() > 0);
			this->MainObject = this->GetPropertiesObject();
		};

		virtual void ForceRefresh()
		{
			if (this->DetailsView)
			{
				this->DetailsView->ForceRefresh();
			}
		}

		MergeObjectType* MainObject = nullptr;
		TSharedPtr<IDetailsView> DetailsView = nullptr;
		TArray<TWeakObjectPtr<UObject>> ObjectsBeingCustomized;

		bool CanAddLodConfig() const
		{
			if (this->MainObject)
			{
				const TArray<FString> Available = this->MainObject->GetLodIndexOptions();
				return Available.Num() > 0;
			}

			return false;
		}

		FReply HandleAddLodConfig() const
		{
			if (MainObject)
			{
				const TArray<FString> Available = this->MainObject->GetLodIndexOptions();
				if (Available.Num() > 0 && Available[0].IsNumeric())
				{
					const int32 NewLodIdx = FCString::Atoi(*Available[0]);
					LodConfigObjectType* LodMergeConf = NewObject<LodConfigObjectType>(MainObject);
					LodMergeConf->LodIdx = NewLodIdx;
					MainObject->LodMergeConfigs.Add(Available[0], LodMergeConf);
					TryExpandConfig(MainObject->LodMergeConfigs.Num() - 1);
				}
			}
			return FReply::Handled();
		}


		void OnConfigChanged() const
		{
			if (this->MainObject)
			{
				for (const TTuple<FString, LodConfigObjectType*>& Entry : this->MainObject->LodMergeConfigs)
				{
					if (Entry.Value && Entry.Value->GetOuter() != this->MainObject)
					{
						Entry.Value->Rename(nullptr, this->MainObject, REN_DontCreateRedirectors);
					}
					if (Entry.Value != nullptr && !Entry.Key.IsEmpty() && Entry.Key.IsNumeric())
					{
						Entry.Value->LodIdx = FCString::Atoi(*Entry.Key);
					}
				}
			}
		}


		void OnConfigResetToDefault(TSharedPtr<IPropertyHandle> PropertyHandle) const
		{
			if (MainObject)
			{
				MainObject->LodMergeConfigs.Empty();
				LodConfigObjectType* Lod0 = NewObject<LodConfigObjectType>(MainObject);
				Lod0->LodIdx = 0;
				MainObject->LodMergeConfigs.Add("0", Lod0);
			}
			TryExpandConfig(0);
		}

		bool IsConfigResetToDefaultVisible(TSharedPtr<IPropertyHandle> PropertyHandle) const
		{
			if (MainObject)
			{
				if (MainObject->LodMergeConfigs.Num() != 1) return true;

				TArray<FString> Keys;
				MainObject->LodMergeConfigs.GetKeys(Keys);
				if (Keys[0] != "0") return true;

				const LodConfigObjectType* Value = MainObject->LodMergeConfigs[Keys[0]];
				return Value->Sections.Num() != 0 || Value->LodIdx != FCString::Atoi(*Keys[0]);
			}

			return false;
		}

		MergeObjectType* GetPropertiesObject() const { return ObjectsBeingCustomized.Num() ? Cast<MergeObjectType>(ObjectsBeingCustomized[0]) : nullptr; }

		void TryExpandConfig(int32 ConfigIdx) const
		{
			if (DetailsView)
			{
				if (IDetailsViewPrivate* Details = static_cast<IDetailsViewPrivate*>(DetailsView.Get()))
				{
					TArray<TWeakPtr<FDetailTreeNode>> Nodes;
					Details->GetHeadNodes(Nodes);
					if (Nodes.Num() == 1)
					{
						FDetailNodeList Children;
						Nodes[0].Pin()->GetChildren(Children);

						for (const TSharedRef<FDetailTreeNode> Child : Children)
						{
							const TSharedPtr<FPropertyNode> PropNode = Child->GetPropertyNode();
							if (!PropNode) continue;

							const FProperty* Prop = PropNode->GetProperty();
							if (!Prop) continue;

							if (Prop->GetName() == GET_MEMBER_NAME_CHECKED(MergeObjectType, LodMergeConfigs))
							{
								FDetailNodeList LodMergeConfigPropEntries;
								Child->GetChildren(LodMergeConfigPropEntries);
								if (LodMergeConfigPropEntries.IsValidIndex(ConfigIdx))
								{
									Details->SetNodeExpansionState(LodMergeConfigPropEntries[ConfigIdx], true, true);
								}
							}
						}
					}
				}
			}
		}
};

class FMagicSectionMergeBakedMaterialsOptionsCustomization : public FMagicSectionMergerCustomizationBase<UMagicMergeMeshSectionMergeOptions_BakedMaterials, UMagicMergeBakedMaterialsLodMergeConfig>
{
	public:
		static TSharedRef<IDetailCustomization> MakeInstance()
		{
			return MakeShared<FMagicSectionMergeBakedMaterialsOptionsCustomization>();
		}

		FMagicSectionMergeBakedMaterialsOptionsCustomization()
		{
		};

		virtual void CustomizeDetails(IDetailLayoutBuilder& DetailBuilder) override;

	private:
		void OnSectionAdded(int32 LodConfigIndex) const;
};

class FMagicSectionMergeTextureBinsOptionsCustomization : public FMagicSectionMergerCustomizationBase<UMagicMergeMeshSectionMergeOptions_Textures, UMagicMergeTextureBinsLodMergeConfig>
{
	public:
		static TSharedRef<IDetailCustomization> MakeInstance()
		{
			return MakeShared<FMagicSectionMergeTextureBinsOptionsCustomization>();
		}

		FMagicSectionMergeTextureBinsOptionsCustomization()
		{
		};

		virtual void CustomizeDetails(IDetailLayoutBuilder& DetailBuilder) override;

	private:
		void OnSectionAdded(int32 LodConfigIndex) const;
};

class FMagicMergeUDIMBakeCustomization : public IDetailCustomization
{
	public:
		static TSharedRef<IDetailCustomization> MakeInstance()
		{
			return MakeShared<FMagicMergeUDIMBakeCustomization>();
		}

		FMagicMergeUDIMBakeCustomization()
		{
		};

		virtual void CustomizeDetails(IDetailLayoutBuilder& DetailBuilder) override;
};
