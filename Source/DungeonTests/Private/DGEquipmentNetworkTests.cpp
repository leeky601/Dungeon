// E1: CQTest FPIENetworkComponent 기반 EquipmentComponent 복제 검증 (Dedicated Server + Client 2개, 단일 프로세스 PIE).
// - EquippedInstanceIds(COND_OwnerOnly): 소유 클라이언트 수신, 비소유 클라이언트 미수신.
// - WeaponVisuals(COND_None): 양쪽 클라이언트 수신, Armor/Accessory 미포함.
// - 시스템 해제/Reset 이후 복제 상태 갱신, 실제 원격 클라이언트의 직접 Mutation 거부.
// 장착 검증 규칙과 Broadcast 횟수 정책은 DGEquipmentTests.cpp(단일 프로세스)에서 검증했으므로 반복하지 않는다.

#include "CQTest.h"
#include "Components/PIENetworkComponent.h"

#if ENABLE_PIE_NETWORK_TEST

#include "DGNetworkTestUtils.h"
#include "DGSessionNetworkTestGameMode.h"
#include "Features/Equipment/DGEquipmentComponent.h"
#include "Features/Inventory/DGSessionInventoryComponent.h"

using namespace DGInventoryNetworkTests;

namespace DGEquipmentNetworkTests
{
	constexpr const TCHAR* ArmorItemPath = TEXT("/Game/Dungeon/Item/DA_ArmorTestItem.DA_ArmorTestItem");
	constexpr const TCHAR* AccessoryItemPath = TEXT("/Game/Dungeon/Item/DA_AccessoryTestItem.DA_AccessoryTestItem");

	// 장비 DA를 읽기 전용으로 로드하고 테스트 전제(분류, 클래스 정합성, 슬롯 호환)를 확인한다.
	inline TStrongObjectPtr<UDGEquipmentData> LoadEquipment(FAutomationTestBase& Test, const TCHAR* Path, EDGEquipmentCategory ExpectedCategory, EDGEquipmentSlot Slot)
	{
		UDGEquipmentData* Data = Cast<UDGEquipmentData>(TSoftObjectPtr<UDGItemData>(FSoftObjectPath(Path)).LoadSynchronous());
		if (Test.TestNotNull(FString::Printf(TEXT("%s loaded as UDGEquipmentData"), Path), Data))
		{
			Test.TestTrue(FString::Printf(TEXT("%s category/slot preconditions"), Path),
				Data->EquipmentCategory == ExpectedCategory && Data->HasConsistentEquipmentCategory() && Data->CanEquipToSlot(Slot));
		}
		return TStrongObjectPtr<UDGEquipmentData>(Data);
	}
}

using namespace DGEquipmentNetworkTests;

NETWORK_TEST_CLASS(EquipmentNetwork, "Dungeon.Equipment.Network")
{
	struct FState : public FBasePIENetworkComponentState
	{
		ADGPlayerState* PlayerStates[NumTestClients] = {};
	};

	enum ESlotIndex { Main, Sub, Arm, Acc, NumSlots };

	FPIENetworkComponent<FState> Network{ TestRunner, TestCommandBuilder, bInitializing };

	TStrongObjectPtr<UDGItemData> Weapon;
	TStrongObjectPtr<UDGItemData> Potion;
	TStrongObjectPtr<UDGEquipmentData> Armor;
	TStrongObjectPtr<UDGEquipmentData> Accessory;
	FDGItemInstanceId Ids[NumTestClients][NumSlots];
	int32 PlayerIds[NumTestClients] = {};

	// 각 클라이언트에서 "다른 플레이어" PlayerState의 Delegate 수신 횟수(인덱스 = 관찰하는 ClientIndex).
	TStrongObjectPtr<UDGInventoryTestListener> OtherEquipmentListeners[NumTestClients];
	TStrongObjectPtr<UDGInventoryTestListener> OtherVisualsListeners[NumTestClients];
	double ObservationStart = 0.0;

	BEFORE_EACH()
	{
		IgnoreEnvironmentWarnings(*TestRunner);
		LoadContentItems(*TestRunner, Weapon, Potion);
		Armor = LoadEquipment(*TestRunner, ArmorItemPath, EDGEquipmentCategory::Armor, EDGEquipmentSlot::Armor);
		Accessory = LoadEquipment(*TestRunner, AccessoryItemPath, EDGEquipmentCategory::Accessory, EDGEquipmentSlot::Accessory);

		FNetworkComponentBuilder<FState>()
			.WithClients(NumTestClients)
			.AsDedicatedServer()
			.WithGameMode(ADGSessionNetworkTestGameMode::StaticClass())
			.Build(Network);
	}

	TArray<FDGItemInstanceId> ExpectedIds(int32 PlayerIndex, std::initializer_list<ESlotIndex> Slots) const
	{
		TArray<FDGItemInstanceId> Result;
		for (ESlotIndex Slot : Slots)
		{
			Result.Add(Ids[PlayerIndex][Slot]);
		}
		return Result;
	}

	// 무기 외형 기대값. 디스크 DA 경로로 비교한다(클라이언트는 복제된 Soft 경로만 가진다).
	TArray<FDGWeaponVisualEntry> ExpectedVisuals(std::initializer_list<EDGEquipmentSlot> Slots) const
	{
		TArray<FDGWeaponVisualEntry> Result;
		for (EDGEquipmentSlot Slot : Slots)
		{
			FDGWeaponVisualEntry& Entry = Result.AddDefaulted_GetRef();
			Entry.Slot = Slot;
			Entry.WeaponData = TSoftObjectPtr<UDGWeaponData>(FSoftObjectPath(WeaponItemPath));
		}
		return Result;
	}

	static bool HasNonWeaponVisual(const UDGEquipmentComponent* Equipment)
	{
		return Equipment->GetWeaponVisuals().ContainsByPredicate([](const FDGWeaponVisualEntry& Entry)
		{
			return Entry.Slot != EDGEquipmentSlot::MainWeapon && Entry.Slot != EDGEquipmentSlot::SubWeapon;
		});
	}

	// PS[1]은 테스트 내내 4슬롯 전체 장착 상태를 유지한다.
	bool OtherPlayerFull(const UDGEquipmentComponent* Equipment, bool bOwnerView) const
	{
		const bool bVisuals = Equipment->GetWeaponVisuals() == ExpectedVisuals({ EDGEquipmentSlot::MainWeapon, EDGEquipmentSlot::SubWeapon });
		return bVisuals && (!bOwnerView || Equipment->GetEquippedInstanceIds() == ExpectedIds(1, { Main, Sub, Arm, Acc }));
	}

	// 해당 클라이언트 관점의 PS[0] 기대 상태. 소유자(Client 0)만 Id 목록을 받고, 외형은 양쪽이 받는다.
	bool PlayerZeroMatches(FState& State, const TArray<FDGItemInstanceId>& Ids0, const TArray<FDGWeaponVisualEntry>& Visuals0) const
	{
		const UDGEquipmentComponent* Equipment = State.PlayerStates[0]->GetEquipmentComponent();
		const bool bIds = State.ClientIndex == 0 ? Equipment->GetEquippedInstanceIds() == Ids0 : Equipment->GetEquippedInstanceIds().IsEmpty();
		return bIds && Equipment->GetWeaponVisuals() == Visuals0
			&& OtherPlayerFull(State.PlayerStates[1]->GetEquipmentComponent(), State.ClientIndex == 1);
	}

	// 비소유 클라이언트가 다른 플레이어의 EquippedInstanceIds를 받으면 즉시 실패로 기록한다.
	bool ReportNonOwnerLeak(FState& State) const
	{
		const int32 Other = 1 - State.ClientIndex;
		const int32 Num = State.PlayerStates[Other]->GetEquipmentComponent()->GetEquippedInstanceIds().Num();
		if (Num != 0)
		{
			TestRunner->AddError(FString::Printf(TEXT("Client %d received EquippedInstanceIds of PS[%d] (%d entries)"), State.ClientIndex, Other, Num));
			return true;
		}
		if (HasNonWeaponVisual(State.PlayerStates[Other]->GetEquipmentComponent()))
		{
			TestRunner->AddError(FString::Printf(TEXT("Client %d received non-weapon WeaponVisuals of PS[%d]"), State.ClientIndex, Other));
			return true;
		}
		return false;
	}

	TEST_METHOD(EquippedIds_OwnerOnly_WeaponVisuals_Public)
	{
		for (auto& PlayerIdsRow : Ids)
		{
			for (FDGItemInstanceId& Id : PlayerIdsRow)
			{
				Id = FDGItemInstanceId::NewInstanceId();
			}
		}

		DGInventoryTests::ExpectWarning(*TestRunner, TEXT("] EquipFromLoadout: called without authority"), 1);
		DGInventoryTests::ExpectWarning(*TestRunner, TEXT("] TryUnequipItem: called without authority"), 1);
		DGInventoryTests::ExpectWarning(*TestRunner, TEXT("] ResetEquipment: called without authority"), 1);

		Network
			.UntilServer(TEXT("Resolve server PlayerStates"), [this](FState& State)
			{
				return ResolveServerPlayerStates(State, State.PlayerStates);
			}, ReplicationTimeout)
			.ThenServer(TEXT("Verify server owner chain"), [this](FState& State)
			{
				APlayerState* const PlayerStates[NumTestClients] = { State.PlayerStates[0], State.PlayerStates[1] };
				TestServerOwnerChain(*TestRunner, State, PlayerStates);
				for (int32 Index = 0; Index < NumTestClients; ++Index)
				{
					PlayerIds[Index] = State.PlayerStates[Index]->GetPlayerId();
					TestRunner->TestNotNull(TEXT("Server EquipmentComponent"), State.PlayerStates[Index]->GetEquipmentComponent());
				}
			})
			.UntilClients(TEXT("Clients resolve both PlayerStates by PlayerId"), [this](FState& State)
			{
				for (int32 Index = 0; Index < NumTestClients; ++Index)
				{
					State.PlayerStates[Index] = FindPlayerStateById<ADGPlayerState>(State.World, PlayerIds[Index]);
					if (!State.PlayerStates[Index])
					{
						return false;
					}
				}
				return State.World->GetFirstPlayerController() && State.World->GetFirstPlayerController()->PlayerState == State.PlayerStates[State.ClientIndex];
			}, ReplicationTimeout)
			.ThenClients(TEXT("Verify client owner chain, components, and bind listeners"), [this](FState& State)
			{
				APlayerState* const PlayerStates[NumTestClients] = { State.PlayerStates[0], State.PlayerStates[1] };
				TestClientOwnerChain(*TestRunner, State, PlayerStates);
				for (int32 Index = 0; Index < NumTestClients; ++Index)
				{
					const UDGEquipmentComponent* Equipment = State.PlayerStates[Index]->GetEquipmentComponent();
					if (TestRunner->TestNotNull(FString::Printf(TEXT("Client %d sees EquipmentComponent of PS[%d]"), State.ClientIndex, Index), Equipment))
					{
						TestRunner->TestEqual(TEXT("EquippedInstanceIds initially empty"), Equipment->GetEquippedInstanceIds().Num(), 0);
						TestRunner->TestEqual(TEXT("WeaponVisuals initially empty"), Equipment->GetWeaponVisuals().Num(), 0);
					}
				}

				UDGEquipmentComponent* OtherEquipment = State.PlayerStates[1 - State.ClientIndex]->GetEquipmentComponent();
				OtherEquipmentListeners[State.ClientIndex].Reset(NewObject<UDGInventoryTestListener>(GetTransientPackage()));
				OtherVisualsListeners[State.ClientIndex].Reset(NewObject<UDGInventoryTestListener>(GetTransientPackage()));
				OtherEquipment->OnEquipmentChanged.AddDynamic(OtherEquipmentListeners[State.ClientIndex].Get(), &UDGInventoryTestListener::HandleChanged);
				OtherEquipment->OnWeaponVisualsChanged.AddDynamic(OtherVisualsListeners[State.ClientIndex].Get(), &UDGInventoryTestListener::HandleChanged);
			})
			.ThenServer(TEXT("Server initializes Loadout and equips all slots via Production API"), [this](FState& State)
			{
				for (int32 Index = 0; Index < NumTestClients; ++Index)
				{
					UDGItemData* SlotData[NumSlots] = { Weapon.Get(), Weapon.Get(), Armor.Get(), Accessory.Get() };
					const EDGEquipmentSlot Slots[NumSlots] = { EDGEquipmentSlot::MainWeapon, EDGEquipmentSlot::SubWeapon, EDGEquipmentSlot::Armor, EDGEquipmentSlot::Accessory };

					TArray<FDGSessionLoadoutEntry> Loadout;
					for (int32 SlotIndex = 0; SlotIndex < NumSlots; ++SlotIndex)
					{
						FDGSessionLoadoutEntry& Entry = Loadout.AddDefaulted_GetRef();
						Entry.InstanceId = Ids[Index][SlotIndex];
						Entry.ItemData = SlotData[SlotIndex];
						Entry.EntryLoadoutSlot = Slots[SlotIndex];
					}
					State.PlayerStates[Index]->GetSessionInventoryComponent()->InitializeSessionInventory(Loadout);

					UDGEquipmentComponent* Equipment = State.PlayerStates[Index]->GetEquipmentComponent();
					for (int32 SlotIndex = 0; SlotIndex < NumSlots; ++SlotIndex)
					{
						TestRunner->TestTrue(FString::Printf(TEXT("Server PS[%d] equip slot %d"), Index, SlotIndex), Equipment->EquipFromLoadout(Ids[Index][SlotIndex]));
					}
					TestRunner->TestTrue(FString::Printf(TEXT("Server PS[%d] EquippedInstanceIds"), Index), Equipment->GetEquippedInstanceIds() == ExpectedIds(Index, { Main, Sub, Arm, Acc }));
					TestRunner->TestTrue(FString::Printf(TEXT("Server PS[%d] WeaponVisuals"), Index), Equipment->GetWeaponVisuals() == ExpectedVisuals({ EDGEquipmentSlot::MainWeapon, EDGEquipmentSlot::SubWeapon }));
				}
			})
			.UntilClients(TEXT("Owner receives Ids, both clients receive weapon visuals"), [this](FState& State)
			{
				return PlayerZeroMatches(State, ExpectedIds(0, { Main, Sub, Arm, Acc }), ExpectedVisuals({ EDGEquipmentSlot::MainWeapon, EDGEquipmentSlot::SubWeapon }));
			}, ReplicationTimeout)
			.ThenServer(TEXT("Start non-owner observation"), [this](FState&) { ObservationStart = FPlatformTime::Seconds(); })
			.UntilClients(TEXT("Non-owner never receives other EquippedInstanceIds"), [this](FState& State)
			{
				return ReportNonOwnerLeak(State) || HasElapsed(ObservationStart, ObservationSeconds);
			}, ReplicationTimeout)
			.ThenClient(TEXT("Owning client calls mutators directly"), 0, [this](FState& State)
			{
				UDGEquipmentComponent* Equipment = State.PlayerStates[0]->GetEquipmentComponent();
				TestRunner->TestFalse(TEXT("Client EquipFromLoadout rejected"), Equipment->EquipFromLoadout(Ids[0][Main]));
				TestRunner->TestFalse(TEXT("Client TryUnequipItem rejected"), Equipment->TryUnequipItem(Ids[0][Main]));
				Equipment->ResetEquipment();
				TestRunner->TestTrue(TEXT("Client local Ids unchanged"), Equipment->GetEquippedInstanceIds() == ExpectedIds(0, { Main, Sub, Arm, Acc }));
				TestRunner->TestTrue(TEXT("Client IsEquipped from replicated Ids"), Equipment->IsEquipped(Ids[0][Arm]));
			})
			.ThenServer(TEXT("Server unequips Armor and MainWeapon of PS[0]"), [this](FState& State)
			{
				UDGEquipmentComponent* Equipment = State.PlayerStates[0]->GetEquipmentComponent();
				TestRunner->TestTrue(TEXT("Server TryUnequipItem Armor"), Equipment->TryUnequipItem(Ids[0][Arm]));
				TestRunner->TestTrue(TEXT("Server TryUnequipItem MainWeapon"), Equipment->TryUnequipItem(Ids[0][Main]));
			})
			.UntilClients(TEXT("Clients observe PS[0] after unequip"), [this](FState& State)
			{
				return ReportNonOwnerLeak(State) || PlayerZeroMatches(State, ExpectedIds(0, { Sub, Acc }), ExpectedVisuals({ EDGEquipmentSlot::SubWeapon }));
			}, ReplicationTimeout)
			.ThenServer(TEXT("Server resets PS[0] equipment"), [this](FState& State)
			{
				State.PlayerStates[0]->GetEquipmentComponent()->ResetEquipment();
				TestRunner->TestEqual(TEXT("Server PS[0] Ids empty"), State.PlayerStates[0]->GetEquipmentComponent()->GetEquippedInstanceIds().Num(), 0);
			})
			.UntilClients(TEXT("Clients observe PS[0] after reset"), [this](FState& State)
			{
				return ReportNonOwnerLeak(State) || PlayerZeroMatches(State, {}, {});
			}, ReplicationTimeout)
			.ThenClients(TEXT("Per-delegate client notifications"), [this](FState& State)
			{
				// 다른 플레이어의 Id 목록은 받지 않으므로 OnEquipmentChanged도 없어야 하고, 공개 외형은 OnRep으로 알림을 받는다.
				TestRunner->TestEqual(FString::Printf(TEXT("Client %d: other PS OnEquipmentChanged count"), State.ClientIndex),
					OtherEquipmentListeners[State.ClientIndex]->BroadcastCount, 0);
				TestRunner->TestTrue(FString::Printf(TEXT("Client %d: other PS OnWeaponVisualsChanged received"), State.ClientIndex),
					OtherVisualsListeners[State.ClientIndex]->BroadcastCount > 0);
				TestRunner->TestEqual(FString::Printf(TEXT("Client %d: other PS EquippedInstanceIds empty"), State.ClientIndex),
					State.PlayerStates[1 - State.ClientIndex]->GetEquipmentComponent()->GetEquippedInstanceIds().Num(), 0);
			})
			.ThenServer(TEXT("Server PS[1] equipment preserved"), [this](FState& State)
			{
				TestRunner->TestTrue(TEXT("Server PS[1] full equipment preserved"), OtherPlayerFull(State.PlayerStates[1]->GetEquipmentComponent(), true));
				TestRunner->TestEqual(TEXT("Server PS[0] Loadout untouched by equipment"), State.PlayerStates[0]->GetSessionInventoryComponent()->GetLoadoutItems().Num(), static_cast<int32>(NumSlots));
			});
	}
};

#endif // ENABLE_PIE_NETWORK_TEST
