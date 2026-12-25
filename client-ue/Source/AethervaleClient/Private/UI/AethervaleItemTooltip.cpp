#include "UI/AethervaleItemTooltip.h"
#include "UI/AethervaleUITheme.h"
#include "ItemCatalog.h"

#include <string>

#include "Styling/CoreStyle.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
	FString TitleCaseFromItemId(const FString& ItemId)
	{
		TArray<FString> Parts;
		ItemId.ParseIntoArray(Parts, TEXT("_"), true);
		FString Out;
		for (int32 i = 0; i < Parts.Num(); ++i)
		{
			FString Word = Parts[i];
			if (!Word.IsEmpty())
			{
				Word = Word.Left(1).ToUpper() + Word.Mid(1).ToLower();
				if (!Out.IsEmpty()) { Out += TEXT(" "); }
				Out += Word;
			}
		}
		return Out.IsEmpty() ? ItemId : Out;
	}

	FString BuildGlyph(const FString& DisplayName)
	{
		TArray<FString> Words;
		DisplayName.ParseIntoArrayWS(Words);
		if (Words.Num() >= 2 && Words[0].Len() > 0 && Words[1].Len() > 0)
		{
			return (Words[0].Left(1) + Words[1].Left(1)).ToUpper();
		}
		return DisplayName.Left(2).ToUpper();
	}
}

FAethervaleItemTooltipData FAethervaleItemTooltipHelper::ResolveItem(const FString& ItemId)
{
	FAethervaleItemTooltipData Data;
	Data.ItemId = ItemId;

	const std::string Utf8Id(TCHAR_TO_UTF8(*ItemId));
	if (const aethervale::FItemDef* Def = aethervale::FItemCatalog::Lookup(Utf8Id))
	{
		Data.DisplayName = UTF8_TO_TCHAR(std::string(Def->name).c_str());
		Data.ShortGlyph = BuildGlyph(Data.DisplayName);
		Data.SuggestedSellGold = static_cast<int32>(Def->sell_value);

		switch (Def->kind)
		{
		case aethervale::EItemKind::Consumable:
			Data.bIsConsumable = true;
			Data.Category = TEXT("Consumable");
			Data.Rarity = EAethervaleItemRarity::Consumable;
			break;
		case aethervale::EItemKind::Equipment:
			Data.bIsEquippable = true;
			if (Def->slot.has_value())
			{
				switch (*Def->slot)
				{
				case aethervale::EEquipSlot::Weapon:  Data.Category = TEXT("Weapon"); break;
				case aethervale::EEquipSlot::Head:    Data.Category = TEXT("Head Armor"); break;
				case aethervale::EEquipSlot::Chest:   Data.Category = TEXT("Chest Armor"); break;
				case aethervale::EEquipSlot::Trinket: Data.Category = TEXT("Trinket"); break;
				}
			}
			else
			{
				Data.Category = TEXT("Equipment");
			}
			switch (Def->rarity)
			{
			case aethervale::EItemRarity::Rare:     Data.Rarity = EAethervaleItemRarity::Rare; break;
			case aethervale::EItemRarity::Uncommon: Data.Rarity = EAethervaleItemRarity::Uncommon; break;
			default:                                Data.Rarity = EAethervaleItemRarity::Common; break;
			}
			break;
		default:
			Data.Category = TEXT("Material");
			switch (Def->rarity)
			{
			case aethervale::EItemRarity::Rare:     Data.Rarity = EAethervaleItemRarity::Rare; break;
			case aethervale::EItemRarity::Uncommon: Data.Rarity = EAethervaleItemRarity::Uncommon; break;
			default:                                Data.Rarity = EAethervaleItemRarity::Common; break;
			}
			break;
		}

		TArray<FString> StatParts;
		if (Def->bonus_hp > 0)    { StatParts.Add(FString::Printf(TEXT("+%u Max HP"), Def->bonus_hp)); }
		if (Def->bonus_power > 0) { StatParts.Add(FString::Printf(TEXT("+%u Power"), Def->bonus_power)); }
		if (Def->bonus_armor > 0) { StatParts.Add(FString::Printf(TEXT("+%u Armor"), Def->bonus_armor)); }
		if (Def->heal_hp > 0)     { StatParts.Add(FString::Printf(TEXT("Restores %u HP"), Def->heal_hp)); }
		if (Def->restore_mana > 0){ StatParts.Add(FString::Printf(TEXT("Restores %u Mana"), Def->restore_mana)); }
		Data.StatSummary = StatParts.Num() > 0
			? FString::Join(StatParts, TEXT(", "))
			: TEXT("Tradeable trophy or vendor item.");

		FString Hint;
		if (Def->class_restriction.has_value())
		{
			const TCHAR* ClsLabel = TEXT("Any");
			switch (*Def->class_restriction)
			{
			case aethervale::ECharacterClass::Warrior: ClsLabel = TEXT("Warrior"); break;
			case aethervale::ECharacterClass::Mage:    ClsLabel = TEXT("Mage"); break;
			case aethervale::ECharacterClass::Cleric:  ClsLabel = TEXT("Cleric"); break;
			}
			Hint = FString::Printf(TEXT("Class: %s  |  Sell: %ug"), ClsLabel, Def->sell_value);
		}
		else
		{
			Hint = FString::Printf(TEXT("Sell value: %ug"), Def->sell_value);
		}
		Data.FlavorNote = Hint;
		return Data;
	}

	const FString Lower = ItemId.ToLower();

	if (Lower.Contains(TEXT("potion")) || Lower.Contains(TEXT("elixir")) || Lower.Contains(TEXT("tonic")) || Lower.Contains(TEXT("bread")) || Lower.Contains(TEXT("ration")))
	{
		Data.DisplayName = TitleCaseFromItemId(ItemId);
		Data.ShortGlyph = BuildGlyph(Data.DisplayName);
		Data.Category = TEXT("Consumable");
		Data.StatSummary = Lower.Contains(TEXT("mana")) ? TEXT("Use: Restores 45 Mana.") : TEXT("Use: Restores 50 Health.");
		Data.FlavorNote = TEXT("Right-click in bag to consume.");
		Data.Rarity = EAethervaleItemRarity::Consumable;
		Data.bIsConsumable = true;
		Data.SuggestedSellGold = 3;
		return Data;
	}

	if (Lower.Contains(TEXT("sword")) || Lower.Contains(TEXT("staff")) || Lower.Contains(TEXT("bow")) || Lower.Contains(TEXT("dagger")) || Lower.Contains(TEXT("axe")) || Lower.Contains(TEXT("wand")))
	{
		Data.DisplayName = TitleCaseFromItemId(ItemId);
		Data.ShortGlyph = BuildGlyph(Data.DisplayName);
		Data.Category = TEXT("Weapon");
		Data.StatSummary = TEXT("+6 Attack / Spell Power");
		Data.FlavorNote = TEXT("Equip to boost combat output.");
		Data.Rarity = Lower.Contains(TEXT("iron")) || Lower.Contains(TEXT("oak")) || Lower.Contains(TEXT("runed"))
			? EAethervaleItemRarity::Uncommon : EAethervaleItemRarity::Common;
		Data.bIsEquippable = true;
		Data.SuggestedSellGold = 12;
		return Data;
	}

	if (Lower.Contains(TEXT("helm")) || Lower.Contains(TEXT("hood")) || Lower.Contains(TEXT("crown")) || Lower.Contains(TEXT("cap")))
	{
		Data.DisplayName = TitleCaseFromItemId(ItemId);
		Data.ShortGlyph = BuildGlyph(Data.DisplayName);
		Data.Category = TEXT("Head Armor");
		Data.StatSummary = TEXT("+20 Max Health, +4 Armor");
		Data.FlavorNote = TEXT("Sturdy frontier headgear.");
		Data.Rarity = Lower.Contains(TEXT("boar")) || Lower.Contains(TEXT("iron"))
			? EAethervaleItemRarity::Uncommon : EAethervaleItemRarity::Common;
		Data.bIsEquippable = true;
		Data.SuggestedSellGold = 10;
		return Data;
	}

	if (Lower.Contains(TEXT("jerkin")) || Lower.Contains(TEXT("tunic")) || Lower.Contains(TEXT("robe")) || Lower.Contains(TEXT("vest")) || Lower.Contains(TEXT("chest")) || Lower.Contains(TEXT("cuirass")))
	{
		Data.DisplayName = TitleCaseFromItemId(ItemId);
		Data.ShortGlyph = BuildGlyph(Data.DisplayName);
		Data.Category = TEXT("Chest Armor");
		Data.StatSummary = TEXT("+30 Max Health, +6 Armor");
		Data.FlavorNote = TEXT("Reinforced armor for Zone 1 wilds.");
		Data.Rarity = Lower.Contains(TEXT("wolf")) || Lower.Contains(TEXT("boar")) || Lower.Contains(TEXT("steel"))
			? EAethervaleItemRarity::Uncommon : EAethervaleItemRarity::Common;
		Data.bIsEquippable = true;
		Data.SuggestedSellGold = 14;
		return Data;
	}

	if (Lower.Contains(TEXT("ring")) || Lower.Contains(TEXT("amulet")) || Lower.Contains(TEXT("charm")) || Lower.Contains(TEXT("trinket")) || Lower.Contains(TEXT("talisman")))
	{
		Data.DisplayName = TitleCaseFromItemId(ItemId);
		Data.ShortGlyph = BuildGlyph(Data.DisplayName);
		Data.Category = TEXT("Trinket");
		Data.StatSummary = TEXT("+4 Power, +15 Max Health");
		Data.FlavorNote = TEXT("Faintly hums with Aethervale magic.");
		Data.Rarity = EAethervaleItemRarity::Rare;
		Data.bIsEquippable = true;
		Data.SuggestedSellGold = 18;
		return Data;
	}

	Data.DisplayName = TitleCaseFromItemId(ItemId);
	Data.ShortGlyph = BuildGlyph(Data.DisplayName);
	Data.Category = TEXT("Material");
	Data.StatSummary = TEXT("Tradeable trophy or crafting reagent.");
	Data.FlavorNote = TEXT("Sell to Merchant Mara at Starter Camp.");
	Data.Rarity = EAethervaleItemRarity::Common;
	Data.SuggestedSellGold = 4;
	return Data;
}

FLinearColor FAethervaleItemTooltipHelper::GetRarityColor(EAethervaleItemRarity Rarity)
{
	switch (Rarity)
	{
	case EAethervaleItemRarity::Uncommon:   return FLinearColor(0.26f, 0.88f, 0.36f, 1.0f);
	case EAethervaleItemRarity::Rare:       return FLinearColor(0.32f, 0.64f, 0.98f, 1.0f);
	case EAethervaleItemRarity::Consumable: return FLinearColor(0.32f, 0.88f, 0.86f, 1.0f);
	default:                                return FAethervaleUITheme::TextPrimary();
	}
}

FString FAethervaleItemTooltipHelper::FormatTooltipText(const FString& ItemId, int32 Quantity)
{
	const FAethervaleItemTooltipData Data = ResolveItem(ItemId);
	FString Out = Quantity > 1
		? FString::Printf(TEXT("%s (x%d)\n%s\n%s"), *Data.DisplayName, Quantity, *Data.Category, *Data.StatSummary)
		: FString::Printf(TEXT("%s\n%s\n%s"), *Data.DisplayName, *Data.Category, *Data.StatSummary);
	if (!Data.FlavorNote.IsEmpty())
	{
		Out += FString::Printf(TEXT("\n%s"), *Data.FlavorNote);
	}
	return Out;
}

TSharedRef<SToolTip> FAethervaleItemTooltipHelper::BuildRichTooltipWidget(
	const FString& ItemId,
	int32 Quantity,
	bool bShowActionHint)
{
	const FAethervaleItemTooltipData Data = ResolveItem(ItemId);
	const FLinearColor RarityColor = GetRarityColor(Data.Rarity);

	return SNew(SToolTip)
		.BorderImage(FCoreStyle::Get().GetBrush("NoBrush"))
		.Content()
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrim())
			.Padding(FMargin(1.5f))
			[
				SNew(SBorder)
				.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.BorderBackgroundColor(FLinearColor(0.04f, 0.05f, 0.08f, 0.96f))
				.Padding(FMargin(10.0f, 8.0f))
				[
					SNew(SBox)
					.MaxDesiredWidth(250.0f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(STextBlock)
							.Text(FText::FromString(Quantity > 1
								? FString::Printf(TEXT("%s (x%d)"), *Data.DisplayName, Quantity)
								: Data.DisplayName))
							.Font(FAethervaleUITheme::MakeFont(11, true))
							.ColorAndOpacity(FSlateColor(RarityColor))
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 4.0f)
						[
							SNew(STextBlock)
							.Text(FText::FromString(Data.Category))
							.Font(FAethervaleUITheme::MakeFont(9, false))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
						[
							SNew(STextBlock)
							.Text(FText::FromString(Data.StatSummary))
							.Font(FAethervaleUITheme::MakeFont(10, false))
							.ColorAndOpacity(FSlateColor(FLinearColor(0.35f, 0.92f, 0.45f, 1.0f)))
							.AutoWrapText(true)
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(STextBlock)
							.Text(FText::FromString(bShowActionHint ? Data.FlavorNote : FString()))
							.Font(FAethervaleUITheme::MakeFont(8, false))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
							.AutoWrapText(true)
							.Visibility(bShowActionHint && !Data.FlavorNote.IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed)
						]
					]
				]
			]
		];
}
