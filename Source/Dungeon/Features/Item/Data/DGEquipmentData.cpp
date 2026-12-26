#include "Features/Item/Data/DGEquipmentData.h"

#include "Features/Item/Data/DGWeaponData.h"

#if WITH_EDITOR
#include "Misc/DataValidation.h"
#endif

bool UDGEquipmentData::CanEquipToSlot(EDGEquipmentSlot Slot) const
{
	switch (EquipmentCategory)
	{
	case EDGEquipmentCategory::Weapon:
		return Slot == EDGEquipmentSlot::MainWeapon || Slot == EDGEquipmentSlot::SubWeapon;
	case EDGEquipmentCategory::Armor:
		return Slot == EDGEquipmentSlot::Armor;
	case EDGEquipmentCategory::Accessory:
		return Slot == EDGEquipmentSlot::Accessory;
	default:
		return false;
	}
}

bool UDGEquipmentData::HasConsistentEquipmentCategory() const
{
	if (EquipmentCategory == EDGEquipmentCategory::None)
	{
		return false;
	}

	const bool bIsWeaponCategory = EquipmentCategory == EDGEquipmentCategory::Weapon;
	return bIsWeaponCategory == IsA<UDGWeaponData>();
}

#if WITH_EDITOR
EDataValidationResult UDGEquipmentData::IsDataValid(FDataValidationContext& Context) const
{
	EDataValidationResult Result = Super::IsDataValid(Context);

	if (EquipmentCategory == EDGEquipmentCategory::None)
	{
		Context.AddError(NSLOCTEXT("DGEquipmentData", "CategoryNone", "EquipmentCategory must not be None."));
		Result = EDataValidationResult::Invalid;
	}
	else if (!HasConsistentEquipmentCategory())
	{
		Context.AddError(NSLOCTEXT("DGEquipmentData", "CategoryClassMismatch", "EquipmentCategory 'Weapon' must be used only by UDGWeaponData, and UDGWeaponData must use 'Weapon'."));
		Result = EDataValidationResult::Invalid;
	}

	return Result;
}
#endif
