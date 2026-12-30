#pragma once

#include "CoreMinimal.h"
#include "Features/Inventory/DGInventoryTypes.h"
#include "Features/Item/DGItemTypes.h"
#include "DGEquipmentTypes.generated.h"

class UDGWeaponData;

// 던전 Runtime Equipment의 서버 전용 장착 기록(실제 장착 상태의 원천). 복제하지 않는다.
// ItemData는 중복 저장하지 않고 SessionInventory LoadoutItems에서 InstanceId로 조회한다.
// 슬롯별 Ability/GE Handle, 스킬트리 선택 상태는 이후 Unit에서 이 구조체에 추가한다.
USTRUCT()
struct FDGEquipmentSlotRecord
{
	GENERATED_BODY()

	UPROPERTY()
	EDGEquipmentSlot Slot = EDGEquipmentSlot::None;

	UPROPERTY()
	FDGItemInstanceId InstanceId;
};

// 모든 클라이언트에 공개되는 무기 외형 정보(MainWeapon/SubWeapon만). Armor/Accessory는 포함하지 않는다.
USTRUCT(BlueprintType)
struct FDGWeaponVisualEntry
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Equipment")
	EDGEquipmentSlot Slot = EDGEquipmentSlot::None;

	UPROPERTY(BlueprintReadOnly, Category = "Equipment")
	TSoftObjectPtr<UDGWeaponData> WeaponData;

	bool operator==(const FDGWeaponVisualEntry& Other) const { return Slot == Other.Slot && WeaponData == Other.WeaponData; }
	bool operator!=(const FDGWeaponVisualEntry& Other) const { return !(*this == Other); }
};
