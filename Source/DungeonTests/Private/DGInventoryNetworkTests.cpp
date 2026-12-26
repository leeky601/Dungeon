// A4: CQTest FPIENetworkComponent 기반 실제 네트워크 검증 (Dedicated Server + Client 2개, 단일 프로세스 PIE).
// - Hub OwnedItems / Session LoadoutItems·LootItems의 COND_OwnerOnly 복제: 소유 클라이언트 수신, 비소유 클라이언트 미수신.
// - 실제 원격 클라이언트(NM_Client, 권한 없음)에서 Production Mutation 직접 호출 시 로컬 거부 + 서버 상태 보존.
//   클라이언트 요청 Server RPC는 아직 구현되지 않았으므로 여기서 검증하지 않는다.
// 단일 프로세스 로직(검증 규칙/경계값/Broadcast 정책)은 A1~A3에서 검증했으므로 반복하지 않는다.

#include "CQTest.h"
#include "Components/PIENetworkComponent.h"

#if ENABLE_PIE_NETWORK_TEST

#include "DGInventoryTestFixture.h"
#include "DGSessionNetworkTestGameMode.h"
#include "Engine/NetConnection.h"
#include "Features/Inventory/DGSessionInventoryComponent.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/Player/DGHubGameMode.h"
#include "Gameplay/Player/DGHubPlayerState.h"
#include "HAL/PlatformTime.h"

namespace DGInventoryNetworkTests
{
	constexpr int32 NumTestClients = 2;

	// 소유 클라이언트 수신 대기 Timeout.
	const FTimespan ReplicationTimeout = FTimespan::FromSeconds(10.0);

	// 비소유 클라이언트 미수신 / 거부 후 상태 불변을 관찰하는 구간. 소유 클라이언트가 이미 수신한 뒤 시작하며,
	// APlayerState 기본 NetUpdateFrequency(1Hz) 기준 2회 이상의 복제 기회를 포함한다.
	constexpr double ObservationSeconds = 2.0;

	// 해당 World의 GameState PlayerArray에서 PlayerId로 같은 PlayerState를 찾는다.
	template <typename TPlayerState>
	TPlayerState* FindPlayerStateById(UWorld* World, int32 PlayerId)
	{
		const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
		if (!GameState)
		{
			return nullptr;
		}

		for (APlayerState* PlayerState : GameState->PlayerArray)
		{
			if (PlayerState && PlayerState->GetPlayerId() == PlayerId)
			{
				return Cast<TPlayerState>(PlayerState);
			}
		}
		return nullptr;
	}

	// 서버 World: Connection → PlayerController → PlayerState 체인으로 Client별 PlayerState를 찾는다.
	template <typename TPlayerState>
	bool ResolveServerPlayerStates(FBasePIENetworkComponentState& State, TPlayerState* (&OutPlayerStates)[NumTestClients])
	{
		for (int32 Index = 0; Index < NumTestClients; ++Index)
		{
			UNetConnection* Connection = State.ClientConnections.IsValidIndex(Index) ? State.ClientConnections[Index] : nullptr;
			APlayerController* PlayerController = Connection ? Connection->PlayerController.Get() : nullptr;
			OutPlayerStates[Index] = PlayerController ? PlayerController->GetPlayerState<TPlayerState>() : nullptr;
			if (!OutPlayerStates[Index])
			{
				return false;
			}
		}
		return true;
	}

	// 서버 Owner 체인 확인: PlayerState Owner = 해당 Connection의 PlayerController, NetConnection 일치, 서버 권한.
	inline void TestServerOwnerChain(FAutomationTestBase& Test, FBasePIENetworkComponentState& State, APlayerState* const (&PlayerStates)[NumTestClients])
	{
		Test.TestEqual(TEXT("Server world is dedicated server"), State.World->GetNetMode(), NM_DedicatedServer);
		Test.TestNotEqual(TEXT("PlayerIds are distinct"), PlayerStates[0]->GetPlayerId(), PlayerStates[1]->GetPlayerId());
		for (int32 Index = 0; Index < NumTestClients; ++Index)
		{
			UNetConnection* Connection = State.ClientConnections[Index];
			Test.TestTrue(FString::Printf(TEXT("Server PS[%d] has authority"), Index), PlayerStates[Index]->HasAuthority());
			Test.TestTrue(FString::Printf(TEXT("Server PS[%d] Owner is connection PlayerController"), Index), PlayerStates[Index]->GetOwner() == Connection->PlayerController.Get());
			Test.TestTrue(FString::Printf(TEXT("Server PS[%d] NetConnection matches"), Index), PlayerStates[Index]->GetNetConnection() == Connection);
		}
	}

	// 클라이언트 Owner 체인 확인: 자기 PlayerState의 Owner는 로컬 PlayerController, 다른 플레이어 PlayerState는 Owner 없음.
	inline void TestClientOwnerChain(FAutomationTestBase& Test, FBasePIENetworkComponentState& State, APlayerState* const (&PlayerStates)[NumTestClients])
	{
		const int32 Own = State.ClientIndex;
		const int32 Other = 1 - Own;
		APlayerController* LocalController = State.World->GetFirstPlayerController();

		Test.TestEqual(FString::Printf(TEXT("Client %d world is NM_Client"), Own), State.World->GetNetMode(), NM_Client);
		Test.TestTrue(FString::Printf(TEXT("Client %d local PlayerController exists"), Own), LocalController != nullptr && LocalController->IsLocalController());
		Test.TestTrue(FString::Printf(TEXT("Client %d own PS is local PlayerController's PS"), Own), LocalController && LocalController->PlayerState == PlayerStates[Own]);
		Test.TestTrue(FString::Printf(TEXT("Client %d own PS Owner is local PlayerController"), Own), PlayerStates[Own]->GetOwner() == LocalController);
		Test.TestNull(FString::Printf(TEXT("Client %d other PS has no Owner"), Own), PlayerStates[Other]->GetOwner());
		Test.TestFalse(FString::Printf(TEXT("Client %d own PS has no authority"), Own), PlayerStates[Own]->HasAuthority());
		Test.TestFalse(FString::Printf(TEXT("Client %d other PS has no authority"), Own), PlayerStates[Other]->HasAuthority());
	}

	inline bool HasElapsed(double StartSeconds, double Seconds)
	{
		return FPlatformTime::Seconds() - StartSeconds >= Seconds;
	}

	// 테스트 대상과 무관한 실행 환경 Warning만 정확한 문구로 한정해 무시한다(Occurrences < 0 = 해당 메시지만 무시).
	// - LogNetPackageMap 2건: FPIENetworkComponent가 매 테스트 CreateNewMap()으로 만드는 미저장 임시 맵(/Temp/...Untitled)의
	//   PersistentLevel/WorldSettings가 네트워크 경로상 안정적인 이름을 갖지 않아 발생한다. 발생 횟수는 프레임 타이밍에 따라 달라진다.
	// - LogAbilitySystem 1건: ADGPlayerState의 ASC가 프로세스 최초로 AbilitySystemGlobals를 초기화할 때 프로젝트
	//   DefaultGame.ini에 GameplayCueNotifyPaths가 없어서 발생한다(프로세스당 최대 1회 — 실행 순서에 따라 0/1회).
	// 네트워크 복제용 ItemData. Transient(메모리 전용) DA는 이름이 네트워크상 안정적이지 않아 TSoftObjectPtr가 Path 대신
	// NetGUID로 직렬화되고 클라이언트에서 해석되지 않는다(FNetBitWriter::operator<<(FSoftObjectPtr&)). 실제 게임과 같이
	// 디스크에서 로드된(경로가 안정적인) 기존 테스트 DA를 읽기 전용으로 로드해 사용한다. 에셋은 수정하지 않는다.
	constexpr const TCHAR* WeaponItemPath = TEXT("/Game/Dungeon/Item/DA_WeaponTestItem.DA_WeaponTestItem");
	constexpr const TCHAR* StackItemPath = TEXT("/Game/Dungeon/Item/DA_TestItem.DA_TestItem");
	constexpr int32 RequiredMaxStackCount = 3;

	// 테스트가 전제로 하는 에셋 조건(개체화 규칙, MaxStackCount)을 확인한다. 실패 시 테스트 본문은 실행되지 않는다.
	inline void LoadContentItems(FAutomationTestBase& Test, TStrongObjectPtr<UDGItemData>& OutWeapon, TStrongObjectPtr<UDGItemData>& OutStack)
	{
		OutWeapon.Reset(TSoftObjectPtr<UDGItemData>(FSoftObjectPath(WeaponItemPath)).LoadSynchronous());
		OutStack.Reset(TSoftObjectPtr<UDGItemData>(FSoftObjectPath(StackItemPath)).LoadSynchronous());

		if (!Test.TestNotNull(TEXT("Weapon test DA loaded"), OutWeapon.Get()) || !Test.TestNotNull(TEXT("Stack test DA loaded"), OutStack.Get()))
		{
			return;
		}

		Test.TestTrue(TEXT("Weapon test DA is UDGWeaponData with ItemType Weapon"),
			OutWeapon->IsA<UDGWeaponData>() && OutWeapon->ItemType == EDGItemType::Weapon);
		Test.TestTrue(TEXT("Stack test DA is a non-instanced ItemType"),
			OutStack->ItemType != EDGItemType::Weapon && OutStack->ItemType != EDGItemType::Equipment);
		Test.TestTrue(FString::Printf(TEXT("Stack test DA MaxStackCount >= %d"), RequiredMaxStackCount), OutStack->MaxStackCount >= RequiredMaxStackCount);
	}

	inline void IgnoreEnvironmentWarnings(FAutomationTestBase& Test)
	{
		// 임시 맵(/Temp/UEDPIE_<n>_Untitled_<n>)의 PersistentLevel과 WorldSettings로만 한정한다 — 테스트 대상 객체의 같은 종류 Warning은 숨기지 않는다.
		Test.AddExpectedMessage(TEXT("FNetGUIDCache::SupportsObject: Level /Temp/UEDPIE_\\d+_Untitled_\\d+\\.Untitled:PersistentLevel NOT Supported\\."),
			ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, -1, /*IsRegex*/ true);
		Test.AddExpectedMessage(TEXT("RegisterNetGUID_Client: Guid with pathname\\. FullNetGUIDPath: \\[\\d+\\]WorldSettings"),
			ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, -1, /*IsRegex*/ true);
		Test.AddExpectedMessagePlain(TEXT("No GameplayCueNotifyPaths were specified in DefaultGame.ini"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, -1);
	}
}

using namespace DGInventoryNetworkTests;

// =============================================================================================
// Hub: ADGHubGameMode → ADGHubPlayerState → UDGHubStorageComponent::OwnedItems
// =============================================================================================

NETWORK_TEST_CLASS(HubStorageNetwork, "Dungeon.Inventory.Network")
{
	struct FState : public FBasePIENetworkComponentState
	{
		// 이 World에서의 Client k 소유 PlayerState (인덱스 = ClientIndex).
		ADGHubPlayerState* PlayerStates[NumTestClients] = {};
	};

	FPIENetworkComponent<FState> Network{ TestRunner, TestCommandBuilder, bInitializing };

	TStrongObjectPtr<UDGItemData> Weapon;
	TStrongObjectPtr<UDGItemData> Potion;
	FDGItemInstanceId WeaponIds[NumTestClients];
	int32 PlayerIds[NumTestClients] = {};
	TStrongObjectPtr<UDGInventoryTestListener> Listener;
	double ObservationStart = 0.0;

	BEFORE_EACH()
	{
		// PIE 네트워크 준비(TEST_METHOD 본문보다 먼저 실행됨) 중 발생하는 환경 Warning을 포함하도록 여기서 등록한다.
		IgnoreEnvironmentWarnings(*TestRunner);
		LoadContentItems(*TestRunner, Weapon, Potion);

		FNetworkComponentBuilder<FState>()
			.WithClients(NumTestClients)
			.AsDedicatedServer()
			.WithGameMode(ADGHubGameMode::StaticClass())
			.Build(Network);
	}

	// 서버 기준 기대 상태: Client 0 = Weapon 1 + Potion 3, Client 1 = Weapon 1.
	bool MatchesExpected(const UDGHubStorageComponent* Hub, int32 ClientIndex) const
	{
		const TArray<FDGOwnedItemEntry>& Items = Hub->GetOwnedItems();
		if (Items.Num() != (ClientIndex == 0 ? 2 : 1))
		{
			return false;
		}

		FDGOwnedItemEntry WeaponEntry;
		if (!Hub->FindEntryByInstanceId(WeaponIds[ClientIndex], WeaponEntry)
			|| WeaponEntry.ItemData != TSoftObjectPtr<UDGItemData>(Weapon.Get()) || WeaponEntry.Count != 1
			|| WeaponEntry.LockState != EDGItemLockState::Available || WeaponEntry.LoadoutSlot != EDGEquipmentSlot::None)
		{
			return false;
		}

		if (ClientIndex == 0)
		{
			const TSoftObjectPtr<UDGItemData> PotionKey(Potion.Get());
			return Items.ContainsByPredicate([&PotionKey](const FDGOwnedItemEntry& Entry)
			{
				return Entry.IsStackItem() && Entry.ItemData == PotionKey && Entry.Count == 3;
			});
		}
		return true;
	}

	TEST_METHOD(OwnedItems_OwnerOnlyReplication_AndRemoteClientRejection)
	{
		for (FDGItemInstanceId& Id : WeaponIds)
		{
			Id = FDGItemInstanceId::NewInstanceId();
		}

		// 원격 클라이언트 직접 호출 거부 (실행 위치: Client World, 로컬 HasAuthority() 가드).
		DGInventoryTests::ExpectWarning(*TestRunner, TEXT("] AddOwnedItem: called without authority"), 2);
		DGInventoryTests::ExpectWarning(*TestRunner, TEXT("] RemoveOwnedItem: called without authority"), 1);
		DGInventoryTests::ExpectWarning(*TestRunner, TEXT("] SetLoadoutEquipment: called without authority"), 1);
		DGInventoryTests::ExpectWarning(*TestRunner, TEXT("] TryBeginDungeonEntry: called without authority"), 1);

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
					TestRunner->TestNotNull(TEXT("Server HubStorageComponent"), State.PlayerStates[Index]->GetHubStorageComponent());
				}
			})
			.UntilClients(TEXT("Clients resolve both PlayerStates by PlayerId"), [this](FState& State)
			{
				for (int32 Index = 0; Index < NumTestClients; ++Index)
				{
					State.PlayerStates[Index] = FindPlayerStateById<ADGHubPlayerState>(State.World, PlayerIds[Index]);
					if (!State.PlayerStates[Index])
					{
						return false;
					}
				}
				return State.World->GetFirstPlayerController() && State.World->GetFirstPlayerController()->PlayerState == State.PlayerStates[State.ClientIndex];
			}, ReplicationTimeout)
			.ThenClients(TEXT("Verify client owner chain and components"), [this](FState& State)
			{
				APlayerState* const PlayerStates[NumTestClients] = { State.PlayerStates[0], State.PlayerStates[1] };
				TestClientOwnerChain(*TestRunner, State, PlayerStates);
				for (int32 Index = 0; Index < NumTestClients; ++Index)
				{
					// 비소유 클라이언트에도 대상 PlayerState와 Component가 존재해야 미수신 검증이 의미를 가진다.
					const UDGHubStorageComponent* Hub = State.PlayerStates[Index]->GetHubStorageComponent();
					if (TestRunner->TestNotNull(FString::Printf(TEXT("Client %d sees HubStorageComponent of PS[%d]"), State.ClientIndex, Index), Hub))
					{
						TestRunner->TestEqual(TEXT("OwnedItems initially empty"), Hub->GetOwnedItems().Num(), 0);
					}
				}
			})
			.ThenServer(TEXT("Server adds items via Production API"), [this](FState& State)
			{
				for (int32 Index = 0; Index < NumTestClients; ++Index)
				{
					FDGOwnedItemEntry Entry;
					Entry.InstanceId = WeaponIds[Index];
					Entry.ItemData = Weapon.Get();
					Entry.Count = 1;
					TestRunner->TestTrue(FString::Printf(TEXT("Server AddOwnedItem weapon for PS[%d]"), Index), State.PlayerStates[Index]->GetHubStorageComponent()->AddOwnedItem(Entry));
				}

				FDGOwnedItemEntry Stack;
				Stack.ItemData = Potion.Get();
				Stack.Count = 3;
				TestRunner->TestTrue(TEXT("Server AddOwnedItem stack for PS[0]"), State.PlayerStates[0]->GetHubStorageComponent()->AddOwnedItem(Stack));
			})
			.UntilClients(TEXT("Owning client receives its own OwnedItems"), [this](FState& State)
			{
				return MatchesExpected(State.PlayerStates[State.ClientIndex]->GetHubStorageComponent(), State.ClientIndex);
			}, ReplicationTimeout)
			.ThenServer(TEXT("Start non-owner observation"), [this](FState&) { ObservationStart = FPlatformTime::Seconds(); })
			.UntilClients(TEXT("Non-owning client never receives other OwnedItems"), [this](FState& State)
			{
				const int32 Other = 1 - State.ClientIndex;
				const int32 Num = State.PlayerStates[Other]->GetHubStorageComponent()->GetOwnedItems().Num();
				if (Num != 0)
				{
					TestRunner->AddError(FString::Printf(TEXT("Client %d received OwnedItems of PS[%d] (%d entries)"), State.ClientIndex, Other, Num));
					return true;
				}
				return HasElapsed(ObservationStart, ObservationSeconds);
			}, ReplicationTimeout)
			.ThenClient(TEXT("Owning client calls mutators directly"), 0, [this](FState& State)
			{
				UDGHubStorageComponent* Hub = State.PlayerStates[0]->GetHubStorageComponent();
				Listener.Reset(NewObject<UDGInventoryTestListener>(GetTransientPackage()));
				Hub->OnHubStorageChanged.AddDynamic(Listener.Get(), &UDGInventoryTestListener::HandleChanged);

				FDGOwnedItemEntry NewEntry;
				NewEntry.InstanceId = FDGItemInstanceId::NewInstanceId();
				NewEntry.ItemData = Weapon.Get();
				NewEntry.Count = 1;
				TArray<FDGSessionLoadoutEntry> OutLoadout;

				TestRunner->TestFalse(TEXT("Client AddOwnedItem rejected"), Hub->AddOwnedItem(NewEntry));
				TestRunner->TestFalse(TEXT("Client RemoveOwnedItem rejected"), Hub->RemoveOwnedItem(WeaponIds[0]));
				TestRunner->TestFalse(TEXT("Client SetLoadoutEquipment rejected"), Hub->SetLoadoutEquipment(WeaponIds[0], EDGEquipmentSlot::MainWeapon));
				TestRunner->TestFalse(TEXT("Client TryBeginDungeonEntry rejected"), Hub->TryBeginDungeonEntry(FGuid::NewGuid(), OutLoadout));
				TestRunner->TestTrue(TEXT("Client local OwnedItems unchanged"), MatchesExpected(Hub, 0));
			})
			.ThenClient(TEXT("Non-owning client calls mutator on other PlayerState"), 1, [this](FState& State)
			{
				FDGOwnedItemEntry NewEntry;
				NewEntry.InstanceId = FDGItemInstanceId::NewInstanceId();
				NewEntry.ItemData = Weapon.Get();
				NewEntry.Count = 1;
				TestRunner->TestFalse(TEXT("Non-owner AddOwnedItem rejected"), State.PlayerStates[0]->GetHubStorageComponent()->AddOwnedItem(NewEntry));
				TestRunner->TestEqual(TEXT("Non-owner local view still empty"), State.PlayerStates[0]->GetHubStorageComponent()->GetOwnedItems().Num(), 0);
			})
			.ThenServer(TEXT("Start post-rejection observation"), [this](FState&) { ObservationStart = FPlatformTime::Seconds(); })
			.UntilClient(TEXT("Owning client state stays unchanged"), 0, [this](FState& State)
			{
				if (!MatchesExpected(State.PlayerStates[0]->GetHubStorageComponent(), 0))
				{
					TestRunner->AddError(TEXT("Owning client OwnedItems changed after rejected calls"));
					return true;
				}
				return HasElapsed(ObservationStart, ObservationSeconds);
			}, ReplicationTimeout)
			.ThenClient(TEXT("No client broadcast after rejected calls"), 0, [this](FState&)
			{
				TestRunner->TestEqual(TEXT("Client OnHubStorageChanged broadcast count"), Listener->BroadcastCount, 0);
			})
			.ThenServer(TEXT("Server state preserved"), [this](FState& State)
			{
				for (int32 Index = 0; Index < NumTestClients; ++Index)
				{
					TestRunner->TestTrue(FString::Printf(TEXT("Server PS[%d] OwnedItems preserved"), Index), MatchesExpected(State.PlayerStates[Index]->GetHubStorageComponent(), Index));
				}
			});
	}
};

// =============================================================================================
// Session: 테스트 GameMode → ADGPlayerState → UDGSessionInventoryComponent::LoadoutItems / LootItems
// =============================================================================================

NETWORK_TEST_CLASS(SessionInventoryNetwork, "Dungeon.Inventory.Network")
{
	struct FState : public FBasePIENetworkComponentState
	{
		ADGPlayerState* PlayerStates[NumTestClients] = {};
	};

	FPIENetworkComponent<FState> Network{ TestRunner, TestCommandBuilder, bInitializing };

	TStrongObjectPtr<UDGItemData> Weapon;
	TStrongObjectPtr<UDGItemData> Potion;
	FDGItemInstanceId LoadoutIds[NumTestClients];
	int32 PlayerIds[NumTestClients] = {};
	TStrongObjectPtr<UDGInventoryTestListener> Listener;
	double ObservationStart = 0.0;

	BEFORE_EACH()
	{
		// PIE 네트워크 준비(TEST_METHOD 본문보다 먼저 실행됨) 중 발생하는 환경 Warning을 포함하도록 여기서 등록한다.
		IgnoreEnvironmentWarnings(*TestRunner);
		LoadContentItems(*TestRunner, Weapon, Potion);

		FNetworkComponentBuilder<FState>()
			.WithClients(NumTestClients)
			.AsDedicatedServer()
			.WithGameMode(ADGSessionNetworkTestGameMode::StaticClass())
			.Build(Network);
	}

	// 기대 상태: Client k = Loadout Weapon 1(MainWeapon) + Loot Potion (k == 0 ? 3 : 2).
	bool MatchesExpected(const UDGSessionInventoryComponent* Session, int32 ClientIndex) const
	{
		FDGSessionLoadoutEntry LoadoutEntry;
		const bool bLoadout = Session->GetLoadoutItems().Num() == 1
			&& Session->FindLoadoutItemByInstanceId(LoadoutIds[ClientIndex], LoadoutEntry)
			&& LoadoutEntry.ItemData == TSoftObjectPtr<UDGItemData>(Weapon.Get())
			&& LoadoutEntry.EntryLoadoutSlot == EDGEquipmentSlot::MainWeapon;

		const TArray<FDGSessionLootEntry>& Loot = Session->GetLootItems();
		const bool bLoot = Loot.Num() == 1 && !Loot[0].InstanceId.HasInstanceId()
			&& Loot[0].ItemData == TSoftObjectPtr<UDGItemData>(Potion.Get()) && Loot[0].Count == (ClientIndex == 0 ? 3 : 2);

		return bLoadout && bLoot;
	}

	TEST_METHOD(LoadoutAndLoot_OwnerOnlyReplication_AndRemoteClientRejection)
	{
		for (FDGItemInstanceId& Id : LoadoutIds)
		{
			Id = FDGItemInstanceId::NewInstanceId();
		}

		DGInventoryTests::ExpectWarning(*TestRunner, TEXT("] AddLootItem: called without authority"), 1);
		DGInventoryTests::ExpectWarning(*TestRunner, TEXT("] RemoveStackLootItem: called without authority"), 1);
		DGInventoryTests::ExpectWarning(*TestRunner, TEXT("] InitializeSessionInventory: called without authority"), 1);
		DGInventoryTests::ExpectWarning(*TestRunner, TEXT("] ResetSessionInventory: called without authority"), 2);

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
					TestRunner->TestNotNull(TEXT("Server SessionInventoryComponent"), State.PlayerStates[Index]->GetSessionInventoryComponent());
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
			.ThenClients(TEXT("Verify client owner chain and components"), [this](FState& State)
			{
				APlayerState* const PlayerStates[NumTestClients] = { State.PlayerStates[0], State.PlayerStates[1] };
				TestClientOwnerChain(*TestRunner, State, PlayerStates);
				for (int32 Index = 0; Index < NumTestClients; ++Index)
				{
					const UDGSessionInventoryComponent* Session = State.PlayerStates[Index]->GetSessionInventoryComponent();
					if (TestRunner->TestNotNull(FString::Printf(TEXT("Client %d sees SessionInventoryComponent of PS[%d]"), State.ClientIndex, Index), Session))
					{
						TestRunner->TestEqual(TEXT("LoadoutItems initially empty"), Session->GetLoadoutItems().Num(), 0);
						TestRunner->TestEqual(TEXT("LootItems initially empty"), Session->GetLootItems().Num(), 0);
					}
				}
			})
			.ThenServer(TEXT("Server initializes Loadout and adds Loot via Production API"), [this](FState& State)
			{
				for (int32 Index = 0; Index < NumTestClients; ++Index)
				{
					UDGSessionInventoryComponent* Session = State.PlayerStates[Index]->GetSessionInventoryComponent();

					FDGSessionLoadoutEntry LoadoutEntry;
					LoadoutEntry.InstanceId = LoadoutIds[Index];
					LoadoutEntry.ItemData = Weapon.Get();
					LoadoutEntry.EntryLoadoutSlot = EDGEquipmentSlot::MainWeapon;
					Session->InitializeSessionInventory({ LoadoutEntry });

					FDGSessionLootEntry LootEntry;
					LootEntry.ItemData = Potion.Get();
					LootEntry.Count = Index == 0 ? 3 : 2;
					TestRunner->TestTrue(FString::Printf(TEXT("Server AddLootItem for PS[%d]"), Index), Session->AddLootItem(LootEntry));
					TestRunner->TestTrue(FString::Printf(TEXT("Server state for PS[%d]"), Index), MatchesExpected(Session, Index));
				}
			})
			.UntilClients(TEXT("Owning client receives its own Loadout and Loot"), [this](FState& State)
			{
				return MatchesExpected(State.PlayerStates[State.ClientIndex]->GetSessionInventoryComponent(), State.ClientIndex);
			}, ReplicationTimeout)
			.ThenServer(TEXT("Start non-owner observation"), [this](FState&) { ObservationStart = FPlatformTime::Seconds(); })
			.UntilClients(TEXT("Non-owning client never receives other Loadout/Loot"), [this](FState& State)
			{
				const int32 Other = 1 - State.ClientIndex;
				const UDGSessionInventoryComponent* Session = State.PlayerStates[Other]->GetSessionInventoryComponent();
				if (Session->GetLoadoutItems().Num() != 0 || Session->GetLootItems().Num() != 0)
				{
					TestRunner->AddError(FString::Printf(TEXT("Client %d received Session inventory of PS[%d] (Loadout %d, Loot %d)"),
						State.ClientIndex, Other, Session->GetLoadoutItems().Num(), Session->GetLootItems().Num()));
					return true;
				}
				return HasElapsed(ObservationStart, ObservationSeconds);
			}, ReplicationTimeout)
			.ThenClient(TEXT("Owning client calls mutators directly"), 0, [this](FState& State)
			{
				UDGSessionInventoryComponent* Session = State.PlayerStates[0]->GetSessionInventoryComponent();
				Listener.Reset(NewObject<UDGInventoryTestListener>(GetTransientPackage()));
				Session->OnSessionInventoryChanged.AddDynamic(Listener.Get(), &UDGInventoryTestListener::HandleChanged);

				FDGSessionLootEntry LootEntry;
				LootEntry.ItemData = Potion.Get();
				LootEntry.Count = 1;

				TestRunner->TestFalse(TEXT("Client AddLootItem rejected"), Session->AddLootItem(LootEntry));
				TestRunner->TestFalse(TEXT("Client RemoveStackLootItem rejected"), Session->RemoveStackLootItem(Potion.Get(), 1));
				Session->InitializeSessionInventory({});
				Session->ResetSessionInventory();
				TestRunner->TestTrue(TEXT("Client local Session inventory unchanged"), MatchesExpected(Session, 0));
			})
			.ThenClient(TEXT("Non-owning client calls mutator on other PlayerState"), 1, [this](FState& State)
			{
				State.PlayerStates[0]->GetSessionInventoryComponent()->ResetSessionInventory();
			})
			.ThenServer(TEXT("Start post-rejection observation"), [this](FState&) { ObservationStart = FPlatformTime::Seconds(); })
			.UntilClient(TEXT("Owning client state stays unchanged"), 0, [this](FState& State)
			{
				if (!MatchesExpected(State.PlayerStates[0]->GetSessionInventoryComponent(), 0))
				{
					TestRunner->AddError(TEXT("Owning client Session inventory changed after rejected calls"));
					return true;
				}
				return HasElapsed(ObservationStart, ObservationSeconds);
			}, ReplicationTimeout)
			.ThenClient(TEXT("No client broadcast after rejected calls"), 0, [this](FState&)
			{
				TestRunner->TestEqual(TEXT("Client OnSessionInventoryChanged broadcast count"), Listener->BroadcastCount, 0);
			})
			.ThenServer(TEXT("Server state preserved"), [this](FState& State)
			{
				for (int32 Index = 0; Index < NumTestClients; ++Index)
				{
					TestRunner->TestTrue(FString::Printf(TEXT("Server PS[%d] Session inventory preserved"), Index), MatchesExpected(State.PlayerStates[Index]->GetSessionInventoryComponent(), Index));
				}
			});
	}
};

#endif // ENABLE_PIE_NETWORK_TEST
