#include "Features/Equipment/DGEquipmentComponent.h"
#include "Net/UnrealNetwork.h"
#include "Dungeon.h"
#include "Features/Inventory/DGSessionInventoryComponent.h"
#include "Features/Item/Data/DGEquipmentData.h"
#include "Features/Item/Data/DGWeaponData.h"

UDGEquipmentComponent::UDGEquipmentComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
}

void UDGEquipmentComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME_CONDITION_NOTIFY(UDGEquipmentComponent, EquippedInstanceIds, COND_OwnerOnly, REPNOTIFY_OnChanged);
	DOREPLIFETIME_CONDITION_NOTIFY(UDGEquipmentComponent, WeaponVisuals,       COND_None,      REPNOTIFY_OnChanged);
}

bool UDGEquipmentComponent::EquipFromLoadout(FDGItemInstanceId InstanceId)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] EquipFromLoadout: called without authority on %s"), *GetNameSafe(Owner));
		return false;
	}

	if (!InstanceId.HasInstanceId())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] EquipFromLoadout: invalid InstanceId on %s"), *Owner->GetName());
		return false;
	}

	const UDGSessionInventoryComponent* SessionInventory = FindSessionInventory();
	if (!SessionInventory)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] EquipFromLoadout: SessionInventoryComponent not found on %s"), *Owner->GetName());
		return false;
	}

	// 장착 대상은 반입 Loadout뿐이다. LootItems의 Id는 여기서 찾을 수 없으므로 자연히 거부된다.
	FDGSessionLoadoutEntry LoadoutEntry;
	if (!SessionInventory->FindLoadoutItemByInstanceId(InstanceId, LoadoutEntry))
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] EquipFromLoadout: InstanceId not in LoadoutItems on %s"), *Owner->GetName());
		return false;
	}

	const EDGEquipmentSlot Slot = LoadoutEntry.EntryLoadoutSlot;
	if (Slot == EDGEquipmentSlot::None)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] EquipFromLoadout: Loadout entry has no slot on %s"), *Owner->GetName());
		return false;
	}

	// 강제 로드하지 않는다 — 로드 책임은 호출자(이후 초기 장착 Unit)에 있다.
	const UDGItemData* LoadedItemData = LoadoutEntry.ItemData.Get();
	if (!LoadedItemData)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] EquipFromLoadout: ItemData not loaded on %s"), *Owner->GetName());
		return false;
	}

	const UDGEquipmentData* EquipmentData = Cast<UDGEquipmentData>(LoadedItemData);
	if (!EquipmentData || !EquipmentData->HasConsistentEquipmentCategory())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] EquipFromLoadout: ItemData is not valid equipment on %s"), *Owner->GetName());
		return false;
	}

	if (!EquipmentData->CanEquipToSlot(Slot))
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] EquipFromLoadout: EquipmentCategory %s is not compatible with slot %s on %s"),
			*UEnum::GetValueAsString(EquipmentData->EquipmentCategory), *UEnum::GetValueAsString(Slot), *Owner->GetName());
		return false;
	}

	if (const FDGEquipmentSlotRecord* ExistingById = SlotRecords.FindByPredicate([InstanceId](const FDGEquipmentSlotRecord& Record) { return Record.InstanceId == InstanceId; }))
	{
		if (ExistingById->Slot == Slot)
		{
			return true; // 같은 Id가 같은 슬롯에 이미 장착됨: no-op 성공
		}

		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] EquipFromLoadout: InstanceId already equipped in another slot (%s) on %s"),
			*UEnum::GetValueAsString(ExistingById->Slot), *Owner->GetName());
		return false;
	}

	if (SlotRecords.ContainsByPredicate([Slot](const FDGEquipmentSlotRecord& Record) { return Record.Slot == Slot; }))
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] EquipFromLoadout: slot %s occupied by another item on %s"),
			*UEnum::GetValueAsString(Slot), *Owner->GetName());
		return false;
	}

	FDGEquipmentSlotRecord& NewRecord = SlotRecords.AddDefaulted_GetRef();
	NewRecord.Slot = Slot;
	NewRecord.InstanceId = InstanceId;

	RebuildProjections();
	return true;
}

bool UDGEquipmentComponent::TryUnequipItem(FDGItemInstanceId InstanceId)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] TryUnequipItem: called without authority on %s"), *GetNameSafe(Owner));
		return false;
	}

	if (!InstanceId.HasInstanceId())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] TryUnequipItem: invalid InstanceId on %s"), *Owner->GetName());
		return false;
	}

	const int32 Index = SlotRecords.IndexOfByPredicate([InstanceId](const FDGEquipmentSlotRecord& Record) { return Record.InstanceId == InstanceId; });
	if (Index == INDEX_NONE)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] TryUnequipItem: InstanceId not equipped on %s"), *Owner->GetName());
		return false;
	}

	SlotRecords.RemoveAt(Index);
	RebuildProjections();
	return true;
}

void UDGEquipmentComponent::ResetEquipment()
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Equipment] ResetEquipment: called without authority on %s"), *GetNameSafe(Owner));
		return;
	}

	if (SlotRecords.IsEmpty())
	{
		return;
	}

	SlotRecords.Reset();
	RebuildProjections();
}

bool UDGEquipmentComponent::IsEquipped(FDGItemInstanceId InstanceId) const
{
	return InstanceId.HasInstanceId() && EquippedInstanceIds.Contains(InstanceId);
}

bool UDGEquipmentComponent::FindEquippedInstanceId(EDGEquipmentSlot Slot, FDGItemInstanceId& OutInstanceId) const
{
	const AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority() || Slot == EDGEquipmentSlot::None)
	{
		return false;
	}

	const FDGEquipmentSlotRecord* Record = SlotRecords.FindByPredicate([Slot](const FDGEquipmentSlotRecord& Candidate) { return Candidate.Slot == Slot; });
	if (!Record)
	{
		return false;
	}

	OutInstanceId = Record->InstanceId;
	return true;
}

UDGSessionInventoryComponent* UDGEquipmentComponent::FindSessionInventory() const
{
	const AActor* Owner = GetOwner();
	return Owner ? Owner->FindComponentByClass<UDGSessionInventoryComponent>() : nullptr;
}

void UDGEquipmentComponent::RebuildProjections()
{
	// 투영 순서를 장착 순서와 무관하게 슬롯 순서로 고정한다(같은 장착 상태 → 같은 배열 → 불필요한 복제/Broadcast 없음).
	TArray<FDGEquipmentSlotRecord> Sorted = SlotRecords;
	Sorted.Sort([](const FDGEquipmentSlotRecord& A, const FDGEquipmentSlotRecord& B) { return A.Slot < B.Slot; });

	const UDGSessionInventoryComponent* SessionInventory = FindSessionInventory();

	TArray<FDGItemInstanceId> NewIds;
	TArray<FDGWeaponVisualEntry> NewVisuals;
	NewIds.Reserve(Sorted.Num());

	for (const FDGEquipmentSlotRecord& Record : Sorted)
	{
		NewIds.Add(Record.InstanceId);

		if (Record.Slot != EDGEquipmentSlot::MainWeapon && Record.Slot != EDGEquipmentSlot::SubWeapon)
		{
			continue; // MVP 외형은 무기만
		}

		FDGSessionLoadoutEntry LoadoutEntry;
		if (!SessionInventory || !SessionInventory->FindLoadoutItemByInstanceId(Record.InstanceId, LoadoutEntry))
		{
			// 장착 시점에는 존재했으므로 정상 흐름에서는 발생하지 않는다(장착 해제 전에 Loadout이 먼저 바뀐 경우).
			UE_LOG(LogDungeon, Warning, TEXT("[Equipment] RebuildProjections: weapon Loadout entry not found for slot %s on %s"),
				*UEnum::GetValueAsString(Record.Slot), *GetNameSafe(GetOwner()));
			continue;
		}

		FDGWeaponVisualEntry& Visual = NewVisuals.AddDefaulted_GetRef();
		Visual.Slot = Record.Slot;
		Visual.WeaponData = TSoftObjectPtr<UDGWeaponData>(LoadoutEntry.ItemData.ToSoftObjectPath());
	}

	const bool bIdsChanged = NewIds != EquippedInstanceIds;
	const bool bVisualsChanged = NewVisuals != WeaponVisuals;

	EquippedInstanceIds = MoveTemp(NewIds);
	WeaponVisuals = MoveTemp(NewVisuals);

	UE_LOG(LogDungeon, Log, TEXT("[Equipment] RebuildProjections: Equipped=%d WeaponVisuals=%d (IdsChanged=%d VisualsChanged=%d) Owner=%s"),
		EquippedInstanceIds.Num(), WeaponVisuals.Num(), bIdsChanged, bVisualsChanged, *GetNameSafe(GetOwner()));

	// 두 투영 갱신이 모두 끝난 뒤, 실제로 바뀐 쪽만 알린다.
	if (bIdsChanged)
	{
		OnEquipmentChanged.Broadcast();
	}
	if (bVisualsChanged)
	{
		OnWeaponVisualsChanged.Broadcast();
	}
}

void UDGEquipmentComponent::OnRep_EquippedInstanceIds()
{
	OnEquipmentChanged.Broadcast();
}

void UDGEquipmentComponent::OnRep_WeaponVisuals()
{
	OnWeaponVisualsChanged.Broadcast();
}
