#pragma once

#include "Components/ActorComponent.h"
#include "Features/Equipment/DGEquipmentTypes.h"
#include "DGEquipmentComponent.generated.h"

class UDGSessionInventoryComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FDGOnEquipmentChanged);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FDGOnWeaponVisualsChanged);

// 던전 Runtime Equipment(실제 장착 상태). ADGPlayerState 소유, SessionInventoryComponent와 형제.
//
// - 장착 대상은 같은 Owner의 SessionInventory LoadoutItems뿐이며 슬롯은 EntryLoadoutSlot을 그대로 쓴다.
//   Loot 장착, 플레이어 주도 교체, 무기 스왑은 없으며 클라이언트 요청 RPC도 제공하지 않는다(시스템 주도 Mutation).
// - SlotRecords(서버 전용)가 원천이고, 복제는 RebuildProjections()로만 갱신되는 두 투영뿐이다.
//   EquippedInstanceIds(COND_OwnerOnly) → OnEquipmentChanged, WeaponVisuals(COND_None) → OnWeaponVisualsChanged.
//   두 프로퍼티의 RepNotify 도착 순서는 보장되지 않으므로 구독자는 서로의 도착을 가정하지 않는다.
// - SessionInventory의 아이템 소유 상태를 변경하지 않는다. "무기 최소 1개"는 던전 입장 정책이며 여기서 강제하지 않는다.
UCLASS(ClassGroup=(DG), meta=(BlueprintSpawnableComponent))
class DUNGEON_API UDGEquipmentComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UDGEquipmentComponent();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// 서버 전용. LoadoutItems의 InstanceId를 EntryLoadoutSlot에 장착한다. ItemData는 이미 로드되어 있어야 한다(강제 로드 없음).
	// 같은 Id가 같은 슬롯에 이미 장착돼 있으면 상태 변경/Broadcast 없이 성공한다. 다른 Id가 점유한 슬롯은 교체하지 않고 실패한다.
	// 실패 시 아무 상태도 바꾸지 않는다.
	bool EquipFromLoadout(FDGItemInstanceId InstanceId);

	// 서버 전용. 시스템 흐름(사망 유실 등)에서 장착을 해제한다. 장착되지 않은 Id는 실패(상태 변경 없음).
	bool TryUnequipItem(FDGItemInstanceId InstanceId);

	// 서버 전용. 모든 장착을 해제한다. 이미 비어 있으면 Broadcast하지 않는다.
	void ResetEquipment();

	// 복제된 EquippedInstanceIds 기준 조회. 서버와 소유 클라이언트에서만 의미가 있다(비소유 클라이언트는 항상 false).
	UFUNCTION(BlueprintPure, Category = "Equipment")
	bool IsEquipped(FDGItemInstanceId InstanceId) const;

	// 서버와 소유 클라이언트용. 슬롯 순서(MainWeapon, SubWeapon, Armor, Accessory)로 정렬된다.
	UFUNCTION(BlueprintPure, Category = "Equipment")
	const TArray<FDGItemInstanceId>& GetEquippedInstanceIds() const { return EquippedInstanceIds; }

	// 모든 머신용. 장착된 무기의 외형 정보(MainWeapon, SubWeapon 순).
	UFUNCTION(BlueprintPure, Category = "Equipment")
	const TArray<FDGWeaponVisualEntry>& GetWeaponVisuals() const { return WeaponVisuals; }

	// 서버 전용 조회. 권한이 없거나 슬롯이 비어 있으면 false.
	bool FindEquippedInstanceId(EDGEquipmentSlot Slot, FDGItemInstanceId& OutInstanceId) const;

	// EquippedInstanceIds가 바뀔 때 Broadcast된다. 서버 Mutation 직후(서버)와 OnRep(소유 클라이언트)에서 발생한다.
	UPROPERTY(BlueprintAssignable, Category = "Equipment")
	FDGOnEquipmentChanged OnEquipmentChanged;

	// WeaponVisuals가 바뀔 때 Broadcast된다. 서버 Mutation 직후(서버)와 OnRep(모든 클라이언트)에서 발생한다.
	UPROPERTY(BlueprintAssignable, Category = "Equipment")
	FDGOnWeaponVisualsChanged OnWeaponVisualsChanged;

private:
	UFUNCTION() void OnRep_EquippedInstanceIds();
	UFUNCTION() void OnRep_WeaponVisuals();

	UDGSessionInventoryComponent* FindSessionInventory() const;

	// SlotRecords에서 두 복제 투영을 다시 만들고, 실제로 바뀐 쪽의 Delegate만 Broadcast한다(두 투영 갱신이 모두 끝난 뒤).
	void RebuildProjections();

	// 서버 전용 장착 기록(슬롯당 최대 1개, InstanceId 중복 없음). 복제하지 않는다.
	UPROPERTY()
	TArray<FDGEquipmentSlotRecord> SlotRecords;

	UPROPERTY(ReplicatedUsing = OnRep_EquippedInstanceIds)
	TArray<FDGItemInstanceId> EquippedInstanceIds;

	UPROPERTY(ReplicatedUsing = OnRep_WeaponVisuals)
	TArray<FDGWeaponVisualEntry> WeaponVisuals;
};
