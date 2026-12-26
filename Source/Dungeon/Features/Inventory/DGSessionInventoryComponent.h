#pragma once

#include "Components/ActorComponent.h"
#include "Features/Inventory/DGInventoryTypes.h"
#include "DGSessionInventoryComponent.generated.h"

class UDGItemData;

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FDGOnSessionInventoryChanged);

// Dungeon 세션 동안만 존재하는 런타임 아이템 상태(PlayerState, Dungeon 서버 한정 생존 —
// SessionProgressComponent와 형제). 세션 시작 시 InitializeSessionInventory(), 종료 시
// ResetSessionInventory()로 리셋된다.
//
// Hub 영구 데이터(UDGHubStorageComponent)를 직접 참조하지 않는다 — Hub -> Session 전달은
// InitializeSessionInventory()의 인자로만 이뤄지며, 실제 Hub 조회/Persistence 연동은 이 Unit
// 범위 밖이다. 06-inventory-hub-rules.md 참고.
UCLASS(ClassGroup=(DG), meta=(BlueprintSpawnableComponent))
class DUNGEON_API UDGSessionInventoryComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UDGSessionInventoryComponent();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// 던전 입장 시 Hub에서 전달된 Loadout 스냅샷으로 초기화하고 Loot을 비운다. 서버 전용.
	// EntryLoadout은 이미 구성된 배열을 호출자가 전달한다(Hub fetch/Persistence는 여기서 수행하지 않음).
	void InitializeSessionInventory(const TArray<FDGSessionLoadoutEntry>& EntryLoadout);

	// 던전 종료 시 Loadout/Loot을 모두 비운다. 서버 전용.
	void ResetSessionInventory();

	UFUNCTION(BlueprintPure, Category = "Inventory")
	const TArray<FDGSessionLoadoutEntry>& GetLoadoutItems() const { return LoadoutItems; }

	UFUNCTION(BlueprintPure, Category = "Inventory")
	const TArray<FDGSessionLootEntry>& GetLootItems() const { return LootItems; }

	// InstanceId로 Loadout(세션 입장 시 반입된 장비 스냅샷) 엔트리를 조회한다. 읽기 전용 — Loadout 자체를
	// 장착 상태로 바꾸는 기능은 Runtime Equipment(이후 Phase) 범위다.
	UFUNCTION(BlueprintCallable, Category = "Inventory")
	bool FindLoadoutItemByInstanceId(FDGItemInstanceId InstanceId, FDGSessionLoadoutEntry& OutEntry) const;

	// 반입 시점 슬롯(EntryLoadoutSlot) 기준으로 Loadout 엔트리를 조회한다.
	UFUNCTION(BlueprintCallable, Category = "Inventory")
	bool GetLoadoutItemInSlot(EDGEquipmentSlot Slot, FDGSessionLoadoutEntry& OutEntry) const;

	// 서버 권한 전용. Instanced/Stack 통합 Add — UDGHubStorageComponent::AddOwnedItem()과 동일 규칙
	// (구조적 유효성, ItemType 기준 개체화 규칙, 중복 InstanceId 금지 — LootItems와 LoadoutItems 모두 검사,
	// Stack은 동일 ItemData에 병합(overflow 없이 MaxStackCount 이내),
	// MaxStackCount는 ItemData가 이미 로드돼 있을 때만 검증 — 강제 LoadSynchronous 없음).
	UFUNCTION(BlueprintCallable, Category = "Inventory")
	bool AddLootItem(const FDGSessionLootEntry& NewEntry);

	// 서버 권한 전용. InstanceId로 Instanced Loot 하나를 제거한다.
	UFUNCTION(BlueprintCallable, Category = "Inventory")
	bool RemoveInstancedLootItem(FDGItemInstanceId InstanceId);

	// 서버 권한 전용. 지정한 ItemData의 Stack Loot 수량을 Count만큼 차감한다. 보유량 초과 요청은 전체 실패.
	// 차감 후 Count가 0이 되면 Entry를 제거한다.
	UFUNCTION(BlueprintCallable, Category = "Inventory")
	bool RemoveStackLootItem(TSoftObjectPtr<UDGItemData> ItemData, int32 Count);

	// ---- Debug (PIE 검증용) ----
	// FDGSessionLootEntry/FDGSessionLoadoutEntry 필드는 BlueprintReadOnly이고 FDGItemInstanceId는 BP에서 생성할 수
	// 없으므로, Loot Mutation을 BP에서 검증하기 위한 얇은 진입점을 둔다. 모두 서버 권한이 없으면 무시 + 경고 로그만
	// 남기며, 실제 상태 변경은 Production API(InitializeSessionInventory/AddLootItem)를 그대로 호출한다.
	// ItemData는 fixture 준비 목적으로만 동기 로드한다(Production 경로는 강제 로드하지 않음).
	// 제거 검증은 Production API인 RemoveInstancedLootItem/RemoveStackLootItem을 직접 호출한다.

	// 장착 가능한 ItemData로 새 InstanceId를 발급해 TargetSlot에 반입된 Loadout 1개로 세션 인벤토리를 초기화한다
	// (Loot은 비워짐). EquipmentCategory 정합성과 TargetSlot 호환성(CanEquipToSlot)을 검증한다.
	// Loadout/Loot 간 InstanceId 중복 검증용. 실패 시 무효 Id를 반환한다.
	UFUNCTION(BlueprintCallable, Category = "Inventory|Debug")
	FDGItemInstanceId Debug_InitializeTestLoadout(TSoftObjectPtr<UDGItemData> ItemData, EDGEquipmentSlot TargetSlot = EDGEquipmentSlot::MainWeapon);

	// Equipment/Weapon ItemData로 새 InstanceId를 발급해 AddLootItem()으로 추가한다. 실패 시 무효 Id를 반환한다.
	UFUNCTION(BlueprintCallable, Category = "Inventory|Debug")
	FDGItemInstanceId Debug_AddTestInstancedLoot(TSoftObjectPtr<UDGItemData> ItemData);

	// 지정한 기존 InstanceId로 AddLootItem()을 호출한다 — 중복 InstanceId 거부 검증용.
	UFUNCTION(BlueprintCallable, Category = "Inventory|Debug")
	bool Debug_AddTestInstancedLootWithId(TSoftObjectPtr<UDGItemData> ItemData, FDGItemInstanceId InstanceId);

	// 스택형 ItemData로 Count만큼 AddLootItem()을 호출한다 — 병합/MaxStackCount 초과 거부 검증용.
	UFUNCTION(BlueprintCallable, Category = "Inventory|Debug")
	bool Debug_AddTestStackLoot(TSoftObjectPtr<UDGItemData> ItemData, int32 Count = 1);

	// Loadout/Loot 상태가 바뀔 때 Broadcast된다. 서버 mutation 직후(서버)/OnRep(클라이언트) 양쪽에서 발생한다.
	UPROPERTY(BlueprintAssignable, Category = "Inventory")
	FDGOnSessionInventoryChanged OnSessionInventoryChanged;

private:
	UFUNCTION() void OnRep_LoadoutItems();
	UFUNCTION() void OnRep_LootItems();

	// InstanceId로 LootItems 내 index를 찾는다(Instanced Loot 전용). 없으면 INDEX_NONE.
	int32 IndexOfInstancedLoot(FDGItemInstanceId InstanceId) const;

	// 동일 ItemData를 가진 Stack Loot Entry의 index를 찾는다. 없으면 INDEX_NONE.
	int32 IndexOfStackLoot(const TSoftObjectPtr<UDGItemData>& ItemData) const;

	// Debug 진입점 공통: 서버 권한 확인 + ItemData 지정/동기 로드 확인. 실패 시 경고 로그 후 false.
	bool Debug_CheckAuthorityAndLoad(const TSoftObjectPtr<UDGItemData>& ItemData, const TCHAR* FunctionName) const;

	// Hub에서 반입된 개체화 장비 스냅샷. Hub Lock/Loadout 관련 필드는 포함하지 않는다.
	UPROPERTY(ReplicatedUsing = OnRep_LoadoutItems)
	TArray<FDGSessionLoadoutEntry> LoadoutItems;

	// 던전 내 획득 아이템.
	UPROPERTY(ReplicatedUsing = OnRep_LootItems)
	TArray<FDGSessionLootEntry> LootItems;
};
