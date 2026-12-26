#include "Features/Inventory/DGSessionInventoryComponent.h"
#include "Net/UnrealNetwork.h"
#include "Dungeon.h"
#include "Features/Item/Data/DGItemData.h"
#include "Features/Item/Data/DGEquipmentData.h"

UDGSessionInventoryComponent::UDGSessionInventoryComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
}

void UDGSessionInventoryComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME_CONDITION_NOTIFY(UDGSessionInventoryComponent, LoadoutItems, COND_OwnerOnly, REPNOTIFY_OnChanged);
	DOREPLIFETIME_CONDITION_NOTIFY(UDGSessionInventoryComponent, LootItems,    COND_OwnerOnly, REPNOTIFY_OnChanged);
}

void UDGSessionInventoryComponent::InitializeSessionInventory(const TArray<FDGSessionLoadoutEntry>& EntryLoadout)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] InitializeSessionInventory: called without authority on %s"), *GetNameSafe(Owner));
		return;
	}

	LoadoutItems = EntryLoadout;
	LootItems.Reset();

	UE_LOG(LogDungeon, Log, TEXT("[Inventory] InitializeSessionInventory: %d Loadout item(s) Owner=%s"),
		LoadoutItems.Num(), *Owner->GetName());

	OnSessionInventoryChanged.Broadcast();
}

void UDGSessionInventoryComponent::ResetSessionInventory()
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] ResetSessionInventory: called without authority on %s"), *GetNameSafe(Owner));
		return;
	}

	// 이 함수는 순수 폐기(discard)다 — Loadout/Loot을 Hub나 다른 영구 저장소로 커밋하지 않는다.
	// TODO(Settlement): UDGSessionSettlementComponent가 구현되면, EndDungeonSession()에서 이 함수를
	// 호출하기 전에 반드시 BuildSettlementSnapshot() 기반 정산(Hub 반영)이 먼저 끝나야 한다.
	// 정산 없이 이 함수가 먼저 호출되면 세션 중 획득/반입 데이터가 그대로 유실된다.
	LoadoutItems.Reset();
	LootItems.Reset();

	UE_LOG(LogDungeon, Log, TEXT("[Inventory] ResetSessionInventory: Owner=%s"), *Owner->GetName());

	OnSessionInventoryChanged.Broadcast();
}

bool UDGSessionInventoryComponent::FindLoadoutItemByInstanceId(FDGItemInstanceId InstanceId, FDGSessionLoadoutEntry& OutEntry) const
{
	if (!InstanceId.HasInstanceId())
	{
		return false;
	}

	for (const FDGSessionLoadoutEntry& Entry : LoadoutItems)
	{
		if (Entry.InstanceId == InstanceId)
		{
			OutEntry = Entry;
			return true;
		}
	}

	return false;
}

bool UDGSessionInventoryComponent::GetLoadoutItemInSlot(EDGEquipmentSlot Slot, FDGSessionLoadoutEntry& OutEntry) const
{
	if (Slot == EDGEquipmentSlot::None)
	{
		return false;
	}

	for (const FDGSessionLoadoutEntry& Entry : LoadoutItems)
	{
		if (Entry.EntryLoadoutSlot == Slot)
		{
			OutEntry = Entry;
			return true;
		}
	}

	return false;
}

bool UDGSessionInventoryComponent::AddLootItem(const FDGSessionLootEntry& NewEntry)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddLootItem: called without authority on %s"), *GetNameSafe(Owner));
		return false;
	}

	if (NewEntry.ItemData.IsNull() || NewEntry.Count < 1)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddLootItem: rejected structurally inconsistent entry on %s"), *Owner->GetName());
		return false;
	}

	const bool bIsInstanced = NewEntry.InstanceId.HasInstanceId();
	if (bIsInstanced && NewEntry.Count != 1)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddLootItem: instanced entry with Count != 1 on %s"), *Owner->GetName());
		return false;
	}

	// ItemData가 이미 로드되어 있을 때만 ItemType 기준 개체화 규칙을 검증한다(강제 로드하지 않음 —
	// HubStorageComponent::AddOwnedItem과 동일한 "로드되어 있을 때만" 정책).
	if (const UDGItemData* LoadedItemData = NewEntry.ItemData.Get())
	{
		const bool bExpectsInstanced = LoadedItemData->ItemType == EDGItemType::Equipment || LoadedItemData->ItemType == EDGItemType::Weapon;
		if (bExpectsInstanced != bIsInstanced)
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddLootItem: rejected entry not matching expected instancing rule (ItemType vs InstanceId) on %s"), *Owner->GetName());
			return false;
		}
	}

	if (bIsInstanced)
	{
		// 동일 물리 아이템이 세션 내에 두 번 존재하지 않도록 Loot뿐 아니라 반입 Loadout도 함께 검사한다.
		const bool bDuplicateInLoot = IndexOfInstancedLoot(NewEntry.InstanceId) != INDEX_NONE;
		const bool bDuplicateInLoadout = LoadoutItems.ContainsByPredicate([&NewEntry](const FDGSessionLoadoutEntry& Entry)
		{
			return Entry.InstanceId == NewEntry.InstanceId;
		});

		if (bDuplicateInLoot || bDuplicateInLoadout)
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddLootItem: rejected duplicate InstanceId (InLoot=%d InLoadout=%d) on %s"),
				bDuplicateInLoot, bDuplicateInLoadout, *Owner->GetName());
			return false;
		}

		LootItems.Add(NewEntry);
		OnSessionInventoryChanged.Broadcast();
		return true;
	}

	int32 MaxStackCount = TNumericLimits<int32>::Max();
	if (const UDGItemData* LoadedItemData = NewEntry.ItemData.Get())
	{
		MaxStackCount = LoadedItemData->MaxStackCount;
	}

	if (MaxStackCount < 1)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddLootItem: rejected stack with invalid MaxStackCount (%d) on %s"), MaxStackCount, *Owner->GetName());
		return false;
	}

	const int32 ExistingIndex = IndexOfStackLoot(NewEntry.ItemData);
	if (ExistingIndex != INDEX_NONE)
	{
		FDGSessionLootEntry& Existing = LootItems[ExistingIndex];
		if (Existing.Count < 1 || Existing.Count > MaxStackCount)
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddLootItem: rejected merge into existing stack with invalid Count (%d, Max %d) on %s"),
				Existing.Count, MaxStackCount, *Owner->GetName());
			return false;
		}

		// 덧셈 전에 남은 용량과 비교한다 — Existing.Count + NewEntry.Count의 int32 overflow 방지.
		if (NewEntry.Count > MaxStackCount - Existing.Count)
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddLootItem: rejected stack merge exceeding MaxStackCount (%d + %d > %d) on %s"),
				Existing.Count, NewEntry.Count, MaxStackCount, *Owner->GetName());
			return false;
		}

		Existing.Count += NewEntry.Count;
	}
	else
	{
		if (NewEntry.Count > MaxStackCount)
		{
			UE_LOG(LogDungeon, Warning, TEXT("[Inventory] AddLootItem: rejected new stack exceeding MaxStackCount (%d > %d) on %s"),
				NewEntry.Count, MaxStackCount, *Owner->GetName());
			return false;
		}

		LootItems.Add(NewEntry);
	}

	OnSessionInventoryChanged.Broadcast();
	return true;
}

bool UDGSessionInventoryComponent::RemoveInstancedLootItem(FDGItemInstanceId InstanceId)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveInstancedLootItem: called without authority on %s"), *GetNameSafe(Owner));
		return false;
	}

	if (!InstanceId.HasInstanceId())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveInstancedLootItem: invalid InstanceId on %s"), *Owner->GetName());
		return false;
	}

	const int32 Index = IndexOfInstancedLoot(InstanceId);
	if (Index == INDEX_NONE)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveInstancedLootItem: entry not found on %s"), *Owner->GetName());
		return false;
	}

	LootItems.RemoveAt(Index);
	OnSessionInventoryChanged.Broadcast();
	return true;
}

bool UDGSessionInventoryComponent::RemoveStackLootItem(TSoftObjectPtr<UDGItemData> ItemData, int32 Count)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveStackLootItem: called without authority on %s"), *GetNameSafe(Owner));
		return false;
	}

	if (Count <= 0)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveStackLootItem: invalid Count (%d) on %s"), Count, *Owner->GetName());
		return false;
	}

	const int32 Index = IndexOfStackLoot(ItemData);
	if (Index == INDEX_NONE)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveStackLootItem: stack not found on %s"), *Owner->GetName());
		return false;
	}

	FDGSessionLootEntry& Existing = LootItems[Index];
	if (Existing.Count < Count)
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory] RemoveStackLootItem: requested Count (%d) exceeds owned Count (%d) on %s"),
			Count, Existing.Count, *Owner->GetName());
		return false;
	}

	Existing.Count -= Count;
	if (Existing.Count == 0)
	{
		LootItems.RemoveAt(Index);
	}

	OnSessionInventoryChanged.Broadcast();
	return true;
}

int32 UDGSessionInventoryComponent::IndexOfInstancedLoot(FDGItemInstanceId InstanceId) const
{
	return LootItems.IndexOfByPredicate([InstanceId](const FDGSessionLootEntry& Entry)
	{
		return Entry.InstanceId == InstanceId;
	});
}

int32 UDGSessionInventoryComponent::IndexOfStackLoot(const TSoftObjectPtr<UDGItemData>& ItemData) const
{
	return LootItems.IndexOfByPredicate([&ItemData](const FDGSessionLootEntry& Entry)
	{
		return !Entry.InstanceId.HasInstanceId() && Entry.ItemData == ItemData;
	});
}

bool UDGSessionInventoryComponent::Debug_CheckAuthorityAndLoad(const TSoftObjectPtr<UDGItemData>& ItemData, const TCHAR* FunctionName) const
{
	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory][Debug][Server] %s: called without authority on %s"), FunctionName, *GetNameSafe(Owner));
		return false;
	}

	if (ItemData.IsNull())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory][Debug][Server] %s: ItemData not set on %s"), FunctionName, *Owner->GetName());
		return false;
	}

	// 디버그 전용 예외: ItemType/MaxStackCount 검증이 실제로 동작하도록 PIE fixture 준비 목적으로 동기 로드한다
	// (UDGHubStorageComponent::Debug_AddTestInstancedItem과 동일). Production 경로(AddLootItem 등)는 강제 로드하지 않는다.
	if (!ItemData.LoadSynchronous())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory][Debug][Server] %s: failed to load ItemData on %s"), FunctionName, *Owner->GetName());
		return false;
	}

	return true;
}

FDGItemInstanceId UDGSessionInventoryComponent::Debug_InitializeTestLoadout(TSoftObjectPtr<UDGItemData> ItemData, EDGEquipmentSlot TargetSlot)
{
	if (!Debug_CheckAuthorityAndLoad(ItemData, TEXT("Debug_InitializeTestLoadout")))
	{
		return FDGItemInstanceId();
	}

	const UDGEquipmentData* EquipmentData = Cast<UDGEquipmentData>(ItemData.Get());
	if (!EquipmentData || !EquipmentData->HasConsistentEquipmentCategory())
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory][Debug][Server] Debug_InitializeTestLoadout: ItemData is not valid equipment on %s"), *GetNameSafe(GetOwner()));
		return FDGItemInstanceId();
	}

	if (!EquipmentData->CanEquipToSlot(TargetSlot))
	{
		UE_LOG(LogDungeon, Warning, TEXT("[Inventory][Debug][Server] Debug_InitializeTestLoadout: EquipmentCategory %s is not compatible with TargetSlot %s on %s"),
			*UEnum::GetValueAsString(EquipmentData->EquipmentCategory), *UEnum::GetValueAsString(TargetSlot), *GetNameSafe(GetOwner()));
		return FDGItemInstanceId();
	}

	FDGSessionLoadoutEntry TestEntry;
	TestEntry.InstanceId = FDGItemInstanceId::NewInstanceId();
	TestEntry.ItemData = ItemData;
	TestEntry.EntryLoadoutSlot = TargetSlot;

	InitializeSessionInventory({ TestEntry });

	UE_LOG(LogDungeon, Log, TEXT("[Inventory][Debug][Server] Debug_InitializeTestLoadout: Owner=%s LoadoutCount=%d LootCount=%d"),
		*GetNameSafe(GetOwner()), LoadoutItems.Num(), LootItems.Num());

	return TestEntry.InstanceId;
}

FDGItemInstanceId UDGSessionInventoryComponent::Debug_AddTestInstancedLoot(TSoftObjectPtr<UDGItemData> ItemData)
{
	if (!Debug_CheckAuthorityAndLoad(ItemData, TEXT("Debug_AddTestInstancedLoot")))
	{
		return FDGItemInstanceId();
	}

	FDGSessionLootEntry TestEntry;
	TestEntry.InstanceId = FDGItemInstanceId::NewInstanceId();
	TestEntry.ItemData = ItemData;
	TestEntry.Count = 1;

	const bool bAdded = AddLootItem(TestEntry);

	UE_LOG(LogDungeon, Log, TEXT("[Inventory][Debug][Server] Debug_AddTestInstancedLoot: Owner=%s bAdded=%d LootCount=%d"),
		*GetNameSafe(GetOwner()), bAdded, LootItems.Num());

	return bAdded ? TestEntry.InstanceId : FDGItemInstanceId();
}

bool UDGSessionInventoryComponent::Debug_AddTestInstancedLootWithId(TSoftObjectPtr<UDGItemData> ItemData, FDGItemInstanceId InstanceId)
{
	if (!Debug_CheckAuthorityAndLoad(ItemData, TEXT("Debug_AddTestInstancedLootWithId")))
	{
		return false;
	}

	FDGSessionLootEntry TestEntry;
	TestEntry.InstanceId = InstanceId;
	TestEntry.ItemData = ItemData;
	TestEntry.Count = 1;

	const bool bAdded = AddLootItem(TestEntry);

	UE_LOG(LogDungeon, Log, TEXT("[Inventory][Debug][Server] Debug_AddTestInstancedLootWithId: Owner=%s bAdded=%d LootCount=%d"),
		*GetNameSafe(GetOwner()), bAdded, LootItems.Num());

	return bAdded;
}

bool UDGSessionInventoryComponent::Debug_AddTestStackLoot(TSoftObjectPtr<UDGItemData> ItemData, int32 Count)
{
	if (!Debug_CheckAuthorityAndLoad(ItemData, TEXT("Debug_AddTestStackLoot")))
	{
		return false;
	}

	FDGSessionLootEntry TestEntry;
	TestEntry.ItemData = ItemData;
	TestEntry.Count = Count;

	const bool bAdded = AddLootItem(TestEntry);

	const int32 StackIndex = IndexOfStackLoot(ItemData);
	const int32 ResultStackCount = StackIndex != INDEX_NONE ? LootItems[StackIndex].Count : 0;

	UE_LOG(LogDungeon, Log, TEXT("[Inventory][Debug][Server] Debug_AddTestStackLoot: Owner=%s RequestedCount=%d bAdded=%d StackCount=%d LootCount=%d"),
		*GetNameSafe(GetOwner()), Count, bAdded, ResultStackCount, LootItems.Num());

	return bAdded;
}

void UDGSessionInventoryComponent::OnRep_LoadoutItems()
{
	OnSessionInventoryChanged.Broadcast();
}

void UDGSessionInventoryComponent::OnRep_LootItems()
{
	OnSessionInventoryChanged.Broadcast();
}
