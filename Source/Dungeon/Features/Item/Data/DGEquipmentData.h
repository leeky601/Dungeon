#pragma once

#include "Features/Item/Data/DGItemData.h"
#include "Features/Item/DGItemTypes.h"
#include "DGEquipmentData.generated.h"

// 장착 가능한 아이템의 공통 데이터. ItemData를 상속해 장비 분류 / 스탯 보너스를 확장한다.
UCLASS()
class DUNGEON_API UDGEquipmentData : public UDGItemData
{
	GENERATED_BODY()

public:
	// 장비 분류. 실제 배치 슬롯은 DataAsset이 아니라 Loadout/Equipment 상태가 가진다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Equipment")
	EDGEquipmentCategory EquipmentCategory = EDGEquipmentCategory::None;

	// 장비 등급 — 기본 스탯(StatBonus) 수치에는 영향을 주지 않는다.
	// 등급이 높을수록 UDGEquipmentSkillTreeData에서 선택 가능한 노드/빌드 확장성이 넓어지는 것으로만 차이를 표현한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Equipment")
	EDGItemRarity Rarity = EDGItemRarity::Common;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Equipment")
	FDGStatBonus StatBonus;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Equipment", meta = (ClampMin = "1"))
	int32 RequiredLevel = 1;

	// 순수 함수: 장비 분류와 슬롯의 호환성만 판단한다(로딩/Lock/소유권/분류-클래스 정합성 검증 없음).
	// Weapon → MainWeapon/SubWeapon, Armor → Armor, Accessory → Accessory. None 분류/None 슬롯은 항상 false.
	UFUNCTION(BlueprintPure, Category = "Equipment")
	bool CanEquipToSlot(EDGEquipmentSlot Slot) const;

	// 순수 함수: EquipmentCategory가 DataAsset 클래스와 정합한지 검사한다.
	// Category != None 이고, Weapon 분류 ⇔ UDGWeaponData 인스턴스여야 한다.
	// IsDataValid(에디터)와 서버 런타임 검증이 같은 기준을 공유하기 위한 함수다 — Data Validation이
	// 런타임 서버 검증을 대체하지 않는다.
	UFUNCTION(BlueprintPure, Category = "Equipment")
	bool HasConsistentEquipmentCategory() const;

#if WITH_EDITOR
	// 부모 검증 결과를 보존한 뒤 EquipmentCategory 정합성을 추가로 검증한다.
	virtual EDataValidationResult IsDataValid(class FDataValidationContext& Context) const override;
#endif
};