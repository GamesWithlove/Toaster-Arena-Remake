// Copyright 2025 Jacob Kostenick, All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "Input/Reply.h"
#include "Interfaces/IMainFrameModule.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Widgets/SWindow.h"
#include "Widgets/Layout/SUniformGridPanel.h"

#define LOCTEXT_NAMESPACE "MagicMergeDetailsViewDialogHelper"

template <typename DetailsClass>
struct FMagicMergeDetailsViewDialogResult
{
	EAppReturnType::Type RetType;
	DetailsClass* Details = nullptr;

	FMagicMergeDetailsViewDialogResult() :
		RetType(EAppReturnType::Type::Cancel)
	{
	}
};

template <typename DetailsClass>
class SMagicMergeDetailsViewDialog : public SWindow
{
	public:
		SLATE_BEGIN_ARGS(SMagicMergeDetailsViewDialog)
			{
			}

			SLATE_ARGUMENT_DEFAULT(float, MaxHeight){2000.0f};
		SLATE_END_ARGS()

		SMagicMergeDetailsViewDialog()
			: Details(nullptr)
		{
		}

		typedef TUniqueFunction<bool (DetailsClass* CurrentValue)> TCanSubmitCallback;
		TCanSubmitCallback CansubmitCallback;

		void Construct(const FArguments& InArgs, const FText& InTitle, DetailsClass* InitialDetails = nullptr, TCanSubmitCallback InCanSubmitCallback = [](DetailsClass* D) { return true; })
		{
			FPropertyEditorModule& PropertyEditorModule = FModuleManager::GetModuleChecked<FPropertyEditorModule>("PropertyEditor");
			this->Title = InTitle;
			this->CansubmitCallback = MoveTemp(InCanSubmitCallback);

			FDetailsViewArgs DetailsViewArgs;
			DetailsViewArgs.bUpdatesFromSelection = false;
			DetailsViewArgs.bLockable = false;
			DetailsViewArgs.bAllowSearch = false;
			DetailsViewArgs.NameAreaSettings = FDetailsViewArgs::HideNameArea;
			DetailsViewArgs.bHideSelectionTip = true;
			DetailsViewArgs.NotifyHook = nullptr;
			DetailsViewArgs.bSearchInitialKeyFocus = false;
			DetailsViewArgs.ViewIdentifier = NAME_None;
			DetailsViewArgs.DefaultsOnlyVisibility = EEditDefaultsOnlyNodeVisibility::Automatic;
			DetailsViewArgs.bShowOptions = false;
			DetailsViewArgs.bAllowMultipleTopLevelObjects = true;
			DetailsPanel = PropertyEditorModule.CreateDetailView(DetailsViewArgs);
			this->Details = InitialDetails ? InitialDetails : NewObject<DetailsClass>();
			DetailsPanel->SetObject(Details);
			DetailsPanel->OnFinishedChangingProperties().AddSP(this, &SMagicMergeDetailsViewDialog::HandlePropsChanged);

			SWindow::Construct
			(
				SWindow::FArguments()
				.Title(InTitle)
				.SupportsMinimize(false)
				.SupportsMaximize(false)
				.HasCloseButton(false)
				.IsTopmostWindow(true)
				.MinWidth(600.f)
				.SizingRule(ESizingRule::Autosized)
				//.ClientSize(FVector2D(900, 800))
				[

					SNew(SVerticalBox)
					+ SVerticalBox::Slot() // Add user input block
					.MaxHeight(InArgs._MaxHeight)
					.Padding(2)
					[
						SNew(SScrollBox)
						+ SScrollBox::Slot()
						[
							SNew(SBorder)
							.BorderImage(FAppStyle::GetBrush("ToolPanel.GroupBorder"))
							[
								SNew(SVerticalBox)
								+ SVerticalBox::Slot()
								.AutoHeight()
								.Padding(0, 10)
								[
									DetailsPanel.ToSharedRef()
								]
								+ SVerticalBox::Slot()
								.AutoHeight()
								[
									SNew(SSeparator)
								]
							]
						]
					]
					+ SVerticalBox::Slot()
					.AutoHeight()
					.HAlign(HAlign_Right)
					.Padding(5)
					[
						SNew(SUniformGridPanel)
						.SlotPadding(FAppStyle::GetMargin("StandardDialog.SlotPadding"))
						.MinDesiredSlotWidth(FAppStyle::GetFloat("StandardDialog.MinDesiredSlotWidth"))
						.MinDesiredSlotHeight(FAppStyle::GetFloat("StandardDialog.MinDesiredSlotHeight"))
						+ SUniformGridPanel::Slot(0, 0)
						.HAlign(HAlign_Left)
						[
							SNew(SButton)
							.HAlign(HAlign_Left)
							.ContentPadding(FAppStyle::GetMargin("StandardDialog.ContentPadding"))
							.Text(LOCTEXT("Cancel", "Cancel"))
							.OnClicked(this, &SMagicMergeDetailsViewDialog<DetailsClass>::OnButtonClick, EAppReturnType::Cancel)
							.IsEnabled(true)
						]
						+ SUniformGridPanel::Slot(2, 0)
						[
							SNew(SButton)
							.HAlign(HAlign_Center)
							.ContentPadding(FAppStyle::GetMargin("StandardDialog.ContentPadding"))
							.Text(LOCTEXT("Continue", "Continue"))
							.ToolTipText(LOCTEXT("Continue", "Continue"))
							.IsEnabled_Lambda
							(
								[this]()
								{
									return this->Details && CansubmitCallback(this->Details);
								}
							)
							.OnClicked(this, &SMagicMergeDetailsViewDialog<DetailsClass>::OnButtonClick, EAppReturnType::Continue)
						]

					]
				]

			);
		}

		/** Displays the dialog in a blocking fashion */
		FMagicMergeDetailsViewDialogResult<DetailsClass> ShowModal()
		{
			GEditor->EditorAddModalWindow(SharedThis(this));
			return SelectedOptions;
		}

		typedef TUniqueFunction<void(FMagicMergeDetailsViewDialogResult<DetailsClass>)> FOnComplete;
		FOnComplete OnComplete;

		typedef TUniqueFunction<void(const FPropertyChangedEvent&, const DetailsClass* Obj)> FOnPropsChanged;
		FOnPropsChanged OnPropsChanged;

		/** Displays the dialog in a NON-blocking fashion, use callback to know when its done */
		void ShowNonBlockingWindow
		(
			FOnComplete CompletedCallback
			, FOnPropsChanged OnPropsChangedCallback = [](const FPropertyChangedEvent&, const DetailsClass* Obj)
			{
			}
		)
		{
			//FSlateApplication::Get().AddWindow(SharedThis(this));
			OnComplete = MoveTemp(CompletedCallback);
			OnPropsChanged = MoveTemp(OnPropsChangedCallback);
			TSharedPtr<SWindow> ParentWindow;
			if (FModuleManager::Get().IsModuleLoaded("MainFrame"))
			{
				IMainFrameModule& MainFrame = FModuleManager::GetModuleChecked<IMainFrameModule>("MainFrame");
				ParentWindow = MainFrame.GetParentWindow();
			}

			if (ParentWindow.IsValid())
			{
				// Parent the window to the main frame 
				FSlateApplication::Get().AddWindowAsNativeChild(SharedThis(this), ParentWindow.ToSharedRef());
			}
			else
			{
				FSlateApplication::Get().AddWindow(SharedThis(this));
			}
		}

		void HandlePropsChanged(const FPropertyChangedEvent& PropertyChangedEvent) const
		{
			if (this->OnPropsChanged)
			{
				this->OnPropsChanged(PropertyChangedEvent, this->Details);
			}
		}

	protected:
		FReply OnButtonClick(EAppReturnType::Type ButtonID)
		{
			SelectedOptions.RetType = ButtonID;
			SelectedOptions.Details = Details;
			RequestDestroyWindow();
			if (OnComplete)
			{
				OnComplete(SelectedOptions);
			}

			return FReply::Handled();
		}

	private:
		FMagicMergeDetailsViewDialogResult<DetailsClass> SelectedOptions;
		TSharedPtr<IDetailsView> DetailsPanel;
		DetailsClass* Details;
};
#undef LOCTEXT_NAMESPACE
