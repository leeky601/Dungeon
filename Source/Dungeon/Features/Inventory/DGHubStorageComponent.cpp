#include "Features/Inventory/DGHubStorageComponent.h"
#include "Net/UnrealNetwork.h"
#include "Dungeon.h"
#include "Features/Item/Data/DGItemData.h"
#include "Features/Item/Data/DGEquipmentData.h"

UDGHubStorageComponent::UDGHubStorageComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
}

void UDGHubStorageComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME_CONDITION_NOTIFY(UDGHubStorageComponent, OwnedItems, COND_OwnerOnly, REPNOTIFY_OnChanged);
}

bool UDGHubStorageComponent::FindEntryByInstanceId(FDGItemInstanceId InstanceId, FDGOwnedItemEntry& OutEntry) const
{
	if (!InstanceId.HasInstanceId())
	{
		return false;
	}

	for (const FDGOwnedItemEntry& Entry : OwnedItems)
	{
		if (Entry.InstanceId == InstanceId)
		{
			OutEntry = Entry;
			return true;
		}
	}

	return false;
}

bool UDGHubStorageComponent::GetLoadoutItemInSlot(EDGEquipmentSlot Slot, FDGOwnedItemEntry& OutEntry) const
{
	if (Slot == EDGEquipmentSlot::None)
	{
		return false;
	}

	for (const FDGOwnedItemEntry& Entry : OwnedItems)
	{
		if (Entry.LoadoutSlot == Slot)
		{
			OutEntry = Entry;
			return true;
		}
	}

	return false;
}

bool UDGHubStorageComponent::BuildSessionLoadout(TArray<FDGSessionLoadoutEntry>& OutLoadout) const
{
	TArray<FDGSessionLoadoutEntry> Result;

	for (const FDGOwnedItemEntry& Entry : OwnedItems)
	{
		if (Entry.LoadoutSlot == EDGEquipmentSlot::None)
		{
			// 미선택 — Snapshot 대상 아님(Stack Item도 정상 상태라면 여기서 걸러진다).
			continue;
		}

		if (Entry.IsStackItem() || !Entry.IsStructurallyConsistent())
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] BuildSessionLoadout: rejected structurally inconsistent loadout entry on %s"), *GetNameSafe(GetOwner()));
			return false;
		}

		// ItemData가 이미 로드되어 있을 때만 EquipmentCategory 정합성과 LoadoutSlot 호환성을 재검증한다
		// (강제 로드하지 않음 — AddOwnedItem의 "로드된 경우에만 추가 검증" 정책과 동일).
		if (const UDGItemData* LoadedItemData = Entry.ItemData.Get())
		{
			const UDGEquipmentData* EquipmentData = Cast<UDGEquipmentData>(LoadedItemData);
			if (!EquipmentData || !EquipmentData->HasConsistentEquipmentCategory() || !EquipmentData->CanEquipToSlot(Entry.LoadoutSlot))
			{
				UE_LOG(LogDungeon, Warning, TEXT("[Inventory] BuildSessionLoadout: rejected entry whose LoadoutSlot isn't compatible with loaded EquipmentData on %s"), *GetNameSafe(GetOwner()));
				return false;
			}
		}

		if (Result.ContainsByPredicate([&Entry](const FDGSessionLoadoutEntry& Existing) { return Existing.InstanceId == Entry.InstanceId; }))
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] BuildSessionLoadout: rejected duplicate InstanceId on %s"), *GetNameSafe(GetOwner()));
			return false;
		}

		if (Result.ContainsByPredicate([&Entry](const FDGSessionLoadoutEntry& Existing) { return Existing.EntryLoadoutSlot == Entry.LoadoutSlot; }))
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] BuildSessionLoadout: rejected duplicate LoadoutSlot on %s"), *GetNameSafe(GetOwner()));
			return false;
		}

		FDGSessionLoadoutEntry SessionEntry;
		SessionEntry.InstanceId = Entry.InstanceId;
		SessionEntry.ItemData = Entry.ItemData;
		SessionEntry.EntryLoadoutSlot = Entry.LoadoutSlot;
		Result.Add(SessionEntry);
	}

	OutLoadout = MoveTemp(Result);
	return true;
}

bool UDGHubStorageComponent::AddOwnedItem(const FDGOwnedItemEntry& NewEntry)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddOwnedItem: called without authority on %s"), *GetNameSafe(Owner));
		return false;
	}

	if (!NewEntry.IsStructurallyConsistent())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddOwnedItem: rejected structurally inconsistent entry on %s"), *Owner->GetName());
		return false;
	}

	// ItemData가 이미 로드되어 있을 때만 ItemType 기준 개체화 규칙을 검증한다(강제 로드하지 않음 —
	// MaxStackCount 검증과 동일한 "로드되어 있을 때만" 정책).
	if (const UDGItemData* LoadedItemData = NewEntry.ItemData.Get())
	{
		if (!NewEntry.MatchesExpectedInstancing(LoadedItemData))
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddOwnedItem: rejected entry not matching expected instancing rule (ItemType vs InstanceId) on %s"), *Owner->GetName());
			return false;
		}
	}

	if (NewEntry.IsInstancedItem())
	{
		if (IndexOfByInstanceId(NewEntry.InstanceId) != INDEX_NONE)
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddOwnedItem: rejected duplicate InstanceId on %s"), *Owner->GetName());
			return false;
		}

		OwnedItems.Add(NewEntry);
		OnHubStorageChanged.Broadcast();
		return true;
	}

	// Stack Item: 강제 동기 로드하지 않는다 — 이미 로드되어 있을 때만 MaxStackCount를 검증한다(로딩은 호출자 책임).
	int32 MaxStackCount = TNumericLimits<int32>::Max();
	if (const UDGItemData* LoadedItemData = NewEntry.ItemData.Get())
	{
		MaxStackCount = LoadedItemData->MaxStackCount;
	}

	if (MaxStackCount < 1)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddOwnedItem: rejected stack with invalid MaxStackCount (%d) on %s"), MaxStackCount, *Owner->GetName());
		return false;
	}

	const int32 ExistingIndex = IndexOfStackByItemData(NewEntry.ItemData);
	if (ExistingIndex != INDEX_NONE)
	{
		FDGOwnedItemEntry& Existing = OwnedItems[ExistingIndex];
		if (Existing.Count < 1 || Existing.Count > MaxStackCount)
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddOwnedItem: rejected merge into existing stack with invalid Count (%d, Max %d) on %s"),
				Existing.Count, MaxStackCount, *Owner->GetName());
			return false;
		}

		// 덧셈 전에 남은 용량과 비교한다 — Existing.Count + NewEntry.Count의 int32 overflow 방지.
		if (NewEntry.Count > MaxStackCount - Existing.Count)
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddOwnedItem: rejected stack merge exceeding MaxStackCount (%d + %d > %d) on %s"),
				Existing.Count, NewEntry.Count, MaxStackCount, *Owner->GetName());
			return false;
		}

		Existing.Count += NewEntry.Count;
	}
	else
	{
		if (NewEntry.Count > MaxStackCount)
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddOwnedItem: rejected new stack exceeding MaxStackCount (%d > %d) on %s"),
				NewEntry.Count, MaxStackCount, *Owner->GetName());
			return false;
		}

		OwnedItems.Add(NewEntry);
	}

	OnHubStorageChanged.Broadcast();
	return true;
}

bool UDGHubStorageComponent::RemoveOwnedItem(FDGItemInstanceId InstanceId)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveOwnedItem: called without authority on %s"), *GetNameSafe(Owner));
		return false;
	}

	if (!InstanceId.HasInstanceId())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveOwnedItem: invalid InstanceId on %s"), *Owner->GetName());
		return false;
	}

	const int32 Index = IndexOfByInstanceId(InstanceId);
	if (Index == INDEX_NONE)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveOwnedItem: entry not found on %s"), *Owner->GetName());
		return false;
	}

	// 던전에 반입된(Locked) 장비는 Hub 측에서 제거할 수 없다 — 소유권 변경은 Settlement에서만 커밋한다.
	if (OwnedItems[Index].LockState == EDGItemLockState::Locked)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveOwnedItem: entry is locked by session %s on %s"),
			*OwnedItems[Index].LockingSessionId.ToString(), *Owner->GetName());
		return false;
	}

	OwnedItems.RemoveAt(Index);
	OnHubStorageChanged.Broadcast();
	return true;
}

bool UDGHubStorageComponent::RemoveStackItem(TSoftObjectPtr<UDGItemData> ItemData, int32 Count)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveStackItem: called without authority on %s"), *GetNameSafe(Owner));
		return false;
	}

	if (Count <= 0)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveStackItem: invalid Count (%d) on %s"), Count, *Owner->GetName());
		return false;
	}

	const int32 Index = IndexOfStackByItemData(ItemData);
	if (Index == INDEX_NONE)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveStackItem: stack not found on %s"), *Owner->GetName());
		return false;
	}

	FDGOwnedItemEntry& Existing = OwnedItems[Index];
	if (Existing.Count < Count)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveStackItem: requested Count (%d) exceeds owned Count (%d) on %s"),
			Count, Existing.Count, *Owner->GetName());
		return false;
	}

	Existing.Count -= Count;
	if (Existing.Count == 0)
	{
		OwnedItems.RemoveAt(Index);
	}

	OnHubStorageChanged.Broadcast();
	return true;
}

bool UDGHubStorageComponent::SetLoadoutEquipment(FDGItemInstanceId InstanceId, EDGEquipmentSlot TargetSlot)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] SetLoadoutEquipment: called without authority on %s"), *GetNameSafe(Owner));
		return false;
	}

	if (!InstanceId.HasInstanceId())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] SetLoadoutEquipment: invalid InstanceId on %s"), *Owner->GetName());
		return false;
	}

	if (TargetSlot == EDGEquipmentSlot::None)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] SetLoadoutEquipment: TargetSlot is None on %s"), *Owner->GetName());
		return false;
	}

	const int32 EntryIndex = IndexOfByInstanceId(InstanceId);
	if (EntryIndex == INDEX_NONE)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] SetLoadoutEquipment: entry not found on %s"), *Owner->GetName());
		return false;
	}

	FDGOwnedItemEntry& Entry = OwnedItems[EntryIndex];
	if (!Entry.IsInstancedItem())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] SetLoadoutEquipment: entry is not an instanced item on %s"), *Owner->GetName());
		return false;
	}

	if (Entry.LockState == EDGItemLockState::Locked)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] SetLoadoutEquipment: entry is locked on %s"), *Owner->GetName());
		return false;
	}

	const UDGItemData* LoadedItemData = Entry.ItemData.Get();
	if (!LoadedItemData)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] SetLoadoutEquipment: ItemData not loaded on %s"), *Owner->GetName());
		return false;
	}

	const UDGEquipmentData* EquipmentData = Cast<UDGEquipmentData>(LoadedItemData);
	if (!EquipmentData || !EquipmentData->HasConsistentEquipmentCategory())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] SetLoadoutEquipment: ItemData is not valid equipment on %s"), *Owner->GetName());
		return false;
	}

	if (!EquipmentData->CanEquipToSlot(TargetSlot))
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] SetLoadoutEquipment: EquipmentCategory %s is not compatible with TargetSlot %s on %s"),
			*UEnum::GetValueAsString(EquipmentData->EquipmentCategory), *UEnum::GetValueAsString(TargetSlot), *Owner->GetName());
		return false;
	}

	if (Entry.LoadoutSlot == TargetSlot)
	{
		// 이미 원하는 최종 상태 — no-op 성공, Broadcast 생략.
		return true;
	}

	// 대상 슬롯의 기존 점유자(자기 자신은 위 no-op 분기에서 걸러짐). Locked면 아무 상태도 바꾸지 않고 실패한다.
	const int32 PreviousIndex = IndexOfLoadoutSlot(TargetSlot);
	if (PreviousIndex != INDEX_NONE && OwnedItems[PreviousIndex].LockState == EDGItemLockState::Locked)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] SetLoadoutEquipment: existing slot occupant is locked on %s"), *Owner->GetName());
		return false;
	}

	// 모든 검증 통과 — 여기서부터 상태 변경.
	if (PreviousIndex != INDEX_NONE)
	{
		OwnedItems[PreviousIndex].LoadoutSlot = EDGEquipmentSlot::None;
	}

	// 다른 슬롯에 있던 Entry라면 이 대입으로 이동한다(이전 슬롯은 자연히 비게 된다).
	Entry.LoadoutSlot = TargetSlot;
	OnHubStorageChanged.Broadcast();
	return true;
}

bool UDGHubStorageComponent::ClearLoadoutEquipment(FDGItemInstanceId InstanceId)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] ClearLoadoutEquipment: called without authority on %s"), *GetNameSafe(Owner));
		return false;
	}

	if (!InstanceId.HasInstanceId())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] ClearLoadoutEquipment: invalid InstanceId on %s"), *Owner->GetName());
		return false;
	}

	const int32 EntryIndex = IndexOfByInstanceId(InstanceId);
	if (EntryIndex == INDEX_NONE)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] ClearLoadoutEquipment: entry not found on %s"), *Owner->GetName());
		return false;
	}

	FDGOwnedItemEntry& Entry = OwnedItems[EntryIndex];
	if (!Entry.IsInstancedItem())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] ClearLoadoutEquipment: entry is not an instanced item on %s"), *Owner->GetName());
		return false;
	}

	if (Entry.LockState == EDGItemLockState::Locked)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] ClearLoadoutEquipment: entry is locked on %s"), *Owner->GetName());
		return false;
	}

	if (Entry.LoadoutSlot == EDGEquipmentSlot::None)
	{
		// 이미 원하는 최종 상태 — no-op 성공, Broadcast 생략.
		return true;
	}

	Entry.LoadoutSlot = EDGEquipmentSlot::None;
	OnHubStorageChanged.Broadcast();
	return true;
}

bool UDGHubStorageComponent::TryBeginDungeonEntry(FGuid SessionId, TArray<FDGSessionLoadoutEntry>& OutLoadout)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] TryBeginDungeonEntry: called without authority on %s"), *GetNameSafe(Owner));
		return false;
	}

	if (!SessionId.IsValid())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] TryBeginDungeonEntry: invalid SessionId on %s"), *Owner->GetName());
		return false;
	}

	TArray<FDGSessionLoadoutEntry> Snapshot;
	if (!BuildSessionLoadout(Snapshot))
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] TryBeginDungeonEntry: BuildSessionLoadout failed on %s"), *Owner->GetName());
		return false;
	}

	// 입장 자격: 무기(MainWeapon 또는 SubWeapon)가 최소 1개 있어야 한다. Hub Loadout 편집 중의 무기 0개 상태는
	// 허용하므로 Set/ClearLoadoutEquipment나 BuildSessionLoadout이 아니라 Lock 직전의 이 관문에서만 검사한다.
	// 분류-슬롯 호환은 ItemData가 로드된 경우 BuildSessionLoadout이 이미 검증했다.
	const bool bHasWeapon = Snapshot.ContainsByPredicate([](const FDGSessionLoadoutEntry& Entry)
	{
		return Entry.EntryLoadoutSlot == EDGEquipmentSlot::MainWeapon || Entry.EntryLoadoutSlot == EDGEquipmentSlot::SubWeapon;
	});
	if (!bHasWeapon)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] TryBeginDungeonEntry: loadout has no weapon on %s"), *Owner->GetName());
		return false;
	}

	// 1st pass: 전체 대상을 먼저 검증만 한다 — 하나라도 실패하면 아무 상태도 바꾸지 않는다.
	TArray<int32> TargetIndices;
	TargetIndices.Reserve(Snapshot.Num());

	for (const FDGSessionLoadoutEntry& SnapshotEntry : Snapshot)
	{
		const int32 Index = IndexOfByInstanceId(SnapshotEntry.InstanceId);
		if (Index == INDEX_NONE)
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] TryBeginDungeonEntry: snapshot entry no longer owned on %s"), *Owner->GetName());
			return false;
		}

		const FDGOwnedItemEntry& OwnedEntry = OwnedItems[Index];

		if (!OwnedEntry.IsInstancedItem())
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] TryBeginDungeonEntry: snapshot entry is not an instanced item on %s"), *Owner->GetName());
			return false;
		}

		if (OwnedEntry.LockState == EDGItemLockState::Locked)
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] TryBeginDungeonEntry: entry already locked by session %s on %s"),
				*OwnedEntry.LockingSessionId.ToString(), *Owner->GetName());
			return false;
		}

		if (OwnedEntry.LoadoutSlot != SnapshotEntry.EntryLoadoutSlot)
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] TryBeginDungeonEntry: entry LoadoutSlot mismatch with snapshot on %s"), *Owner->GetName());
			return false;
		}

		TargetIndices.Add(Index);
	}

	// 2nd pass: 검증을 모두 통과한 뒤에만 실제로 Lock을 적용한다.
	for (const int32 Index : TargetIndices)
	{
		OwnedItems[Index].LockState = EDGItemLockState::Locked;
		OwnedItems[Index].LockingSessionId = SessionId;
	}

	OutLoadout = Snapshot;

	if (TargetIndices.Num() > 0)
	{
		OnHubStorageChanged.Broadcast();
	}

	UE_LOG(LogDungeon, Log, TEXT("[Inventory] TryBeginDungeonEntry: locked %d item(s) for session %s on %s"),
		TargetIndices.Num(), *SessionId.ToString(), *Owner->GetName());

	return true;
}

bool UDGHubStorageComponent::ReleaseDungeonEntryLocks(FGuid SessionId)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] ReleaseDungeonEntryLocks: called without authority on %s"), *GetNameSafe(Owner));
		return false;
	}

	if (!SessionId.IsValid())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] ReleaseDungeonEntryLocks: invalid SessionId on %s"), *Owner->GetName());
		return false;
	}

	int32 ReleasedCount = 0;
	for (FDGOwnedItemEntry& Entry : OwnedItems)
	{
		if (Entry.LockState == EDGItemLockState::Locked && Entry.LockingSessionId == SessionId)
		{
			Entry.LockState = EDGItemLockState::Available;
			Entry.LockingSessionId.Invalidate();
			++ReleasedCount;
		}
	}

	if (ReleasedCount > 0)
	{
		OnHubStorageChanged.Broadcast();
	}

	UE_LOG(LogDungeon, Log, TEXT("[Inventory] ReleaseDungeonEntryLocks: released %d item(s) for session %s on %s"),
		ReleasedCount, *SessionId.ToString(), *Owner->GetName());

	return true;
}

int32 UDGHubStorageComponent::IndexOfByInstanceId(FDGItemInstanceId InstanceId) const
{
	return OwnedItems.IndexOfByPredicate([InstanceId](const FDGOwnedItemEntry& Entry)
	{
		return Entry.InstanceId == InstanceId;
	});
}

int32 UDGHubStorageComponent::IndexOfStackByItemData(const TSoftObjectPtr<UDGItemData>& ItemData) const
{
	return OwnedItems.IndexOfByPredicate([&ItemData](const FDGOwnedItemEntry& Entry)
	{
		return Entry.IsStackItem() && Entry.ItemData == ItemData;
	});
}

int32 UDGHubStorageComponent::IndexOfLoadoutSlot(EDGEquipmentSlot Slot) const
{
	return OwnedItems.IndexOfByPredicate([Slot](const FDGOwnedItemEntry& Entry)
	{
		return Entry.LoadoutSlot == Slot;
	});
}

void UDGHubStorageComponent::Debug_AddTestOwnedItem(TSoftObjectPtr<UDGItemData> ItemData, int32 Count)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory][Debug][Server] Debug_AddTestOwnedItem: called without authority on %s"), *GetNameSafe(Owner));
		return;
	}

	if (ItemData.IsNull())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory][Debug][Server] Debug_AddTestOwnedItem: ItemData not set on %s"), *Owner->GetName());
		return;
	}

	if (Count <= 0)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory][Debug][Server] Debug_AddTestOwnedItem: invalid Count (%d) on %s"), Count, *Owner->GetName());
		return;
	}

	FDGOwnedItemEntry TestEntry;
	TestEntry.ItemData = ItemData;
	TestEntry.Count = Count;

	const bool bAdded = AddOwnedItem(TestEntry);

	const int32 StackIndex = IndexOfStackByItemData(ItemData);
	const int32 ResultStackCount = StackIndex != INDEX_NONE ? OwnedItems[StackIndex].Count : 0;

	UE_LOG(LogDungeon, Log, TEXT("[Inventory][Debug][Server] Debug_AddTestOwnedItem: PlayerState=%s RequestedCount=%d bAdded=%d StackCount=%d OwnedItemsCount=%d"),
		*Owner->GetName(), Count, bAdded, ResultStackCount, OwnedItems.Num());
}

FDGItemInstanceId UDGHubStorageComponent::Debug_AddTestInstancedItem(TSoftObjectPtr<UDGItemData> ItemData)
{
	// 서버 권한 검사를 데이터 준비(동기 로드)보다 먼저 수행한다.
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory][Debug][Server] Debug_AddTestInstancedItem: called without authority on %s"), *GetNameSafe(Owner));
		return FDGItemInstanceId();
	}

	if (ItemData.IsNull())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory][Debug][Server] Debug_AddTestInstancedItem: ItemData not set on %s"), *Owner->GetName());
		return FDGItemInstanceId();
	}

	// 디버그 전용 예외: SetLoadoutEquipment 검증(ItemData가 이미 로드돼 있어야 함)을 실제로 통과시키기 위해
	// 이 호출자(Debug 함수)가 PIE 테스트 fixture 준비 목적으로 명시적으로 동기 로드한다.
	// Production Mutation 경로(SetLoadoutEquipment 등)는 강제 로드하지 않는다 — 이 예외를 확장하지 않는다.
	if (!ItemData.LoadSynchronous())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory][Debug][Server] Debug_AddTestInstancedItem: failed to load ItemData on %s."), *Owner->GetName());
		return FDGItemInstanceId();
	}

	FDGOwnedItemEntry TestEntry;
	TestEntry.InstanceId = FDGItemInstanceId::NewInstanceId();
	TestEntry.ItemData = ItemData;
	TestEntry.Count = 1;

	const bool bAdded = AddOwnedItem(TestEntry);

	UE_LOG(LogDungeon, Log, TEXT("[Inventory][Debug][Server] Debug_AddTestInstancedItem: PlayerState=%s ItemData=%s bAdded=%d OwnedItemsCount=%d"),
		*Owner->GetName(), *ItemData.GetAssetName(), bAdded, OwnedItems.Num());

	return bAdded ? TestEntry.InstanceId : FDGItemInstanceId();
}

void UDGHubStorageComponent::OnRep_OwnedItems()
{
	UE_LOG(LogDungeon, Log, TEXT("[Inventory][Debug][Client] OnRep_OwnedItems: PlayerState=%s OwnedItemsCount=%d"),
		*GetNameSafe(GetOwner()), OwnedItems.Num());

	OnHubStorageChanged.Broadcast();
}
