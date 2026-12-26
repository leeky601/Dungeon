// A3: SessionInventory 회귀 테스트(S1 중복 InstanceId, S2 Debug_InitializeTestLoadout 분류/슬롯 검증,
// Instanced/Stack Add/Remove 경계값, 단일 프로세스 서버 권한 분기). Production API와 Debug 진입점만 호출한다.
// 실제 네트워크 복제(OwnerOnly)와 원격 클라이언트 거부는 A4(CQTest) 범위다.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "DGInventoryTestFixture.h"
#include "Features/Inventory/DGSessionInventoryComponent.h"

using namespace DGInventoryTests;

namespace DGInventoryTests
{
	// 테스트 1개 분량의 독립 환경: Test World + 서버 권한 Owner Actor + SessionInventoryComponent + Broadcast 수신자.
	// Hub와 데이터 구조/불변식이 다르므로 FHubFixture와 공통화하지 않는다.
	class FSessionFixture
	{
	public:
		struct FState
		{
			TArray<FDGSessionLoadoutEntry> Loadout;
			TArray<FDGSessionLootEntry> Loot;
		};

		explicit FSessionFixture(FAutomationTestBase& InTest) : Test(InTest) {}

		~FSessionFixture()
		{
			if (Session && Listener)
			{
				Session->OnSessionInventoryChanged.RemoveAll(Listener.Get());
			}

			if (Owner)
			{
				Owner->Destroy();
			}

			if (World.GetTestWorld())
			{
				World.DestroyTestWorld(false);
				World.ForwardErrorMessages(&Test);
			}
		}

		bool Initialize()
		{
			if (!World.CreateTestWorld(EWorldType::Game))
			{
				World.ForwardErrorMessages(&Test);
				return false;
			}

			Owner = World.GetTestWorld()->SpawnActor<AActor>();
			if (!Test.TestNotNull(TEXT("Owner actor spawned"), Owner))
			{
				return false;
			}

			Session = NewObject<UDGSessionInventoryComponent>(Owner, TEXT("SessionInventoryComponent"));
			Session->RegisterComponent();

			Listener.Reset(NewObject<UDGInventoryTestListener>(GetTransientPackage()));
			Session->OnSessionInventoryChanged.AddDynamic(Listener.Get(), &UDGInventoryTestListener::HandleChanged);

			return Test.TestTrue(TEXT("Owner has authority"), Owner->HasAuthority());
		}

		// Production API(AddLootItem)로 Instanced Loot를 추가한다.
		bool AddInstancedLoot(UDGItemData* Data, FDGItemInstanceId InstanceId)
		{
			FDGSessionLootEntry Entry;
			Entry.InstanceId = InstanceId;
			Entry.ItemData = Data;
			Entry.Count = 1;
			return Session->AddLootItem(Entry);
		}

		// Production API(AddLootItem)로 Stack Loot를 추가한다.
		bool AddStackLoot(UDGItemData* Data, int32 Count)
		{
			FDGSessionLootEntry Entry;
			Entry.ItemData = Data;
			Entry.Count = Count;
			return Session->AddLootItem(Entry);
		}

		int32 GetStackCount(UDGItemData* Data) const
		{
			const TSoftObjectPtr<UDGItemData> Key(Data);
			for (const FDGSessionLootEntry& Entry : Session->GetLootItems())
			{
				if (!Entry.InstanceId.HasInstanceId() && Entry.ItemData == Key)
				{
					return Entry.Count;
				}
			}
			return 0;
		}

		bool LootHas(FDGItemInstanceId InstanceId) const
		{
			return Session->GetLootItems().ContainsByPredicate([InstanceId](const FDGSessionLootEntry& Entry)
			{
				return Entry.InstanceId == InstanceId;
			});
		}

		void ResetBroadcastCount() { Listener->BroadcastCount = 0; }
		int32 GetBroadcastCount() const { return Listener->BroadcastCount; }

		FState Snapshot() const { return { Session->GetLoadoutItems(), Session->GetLootItems() }; }

		// 실패/no-op 후 Loadout/Loot 전체가 이전과 동일한지 확인한다.
		void TestUnchanged(const TCHAR* What, const FState& Before) const
		{
			const TArray<FDGSessionLoadoutEntry>& Loadout = Session->GetLoadoutItems();
			if (Test.TestEqual(FString::Printf(TEXT("%s: Loadout count"), What), Loadout.Num(), Before.Loadout.Num()))
			{
				for (int32 Index = 0; Index < Loadout.Num(); ++Index)
				{
					const FDGSessionLoadoutEntry& A = Before.Loadout[Index];
					const FDGSessionLoadoutEntry& B = Loadout[Index];
					Test.TestTrue(FString::Printf(TEXT("%s: Loadout[%d] unchanged"), What, Index),
						A.InstanceId == B.InstanceId && A.ItemData == B.ItemData && A.EntryLoadoutSlot == B.EntryLoadoutSlot);
				}
			}

			const TArray<FDGSessionLootEntry>& Loot = Session->GetLootItems();
			if (Test.TestEqual(FString::Printf(TEXT("%s: Loot count"), What), Loot.Num(), Before.Loot.Num()))
			{
				for (int32 Index = 0; Index < Loot.Num(); ++Index)
				{
					const FDGSessionLootEntry& A = Before.Loot[Index];
					const FDGSessionLootEntry& B = Loot[Index];
					Test.TestTrue(FString::Printf(TEXT("%s: Loot[%d] unchanged"), What, Index),
						A.InstanceId == B.InstanceId && A.ItemData == B.ItemData && A.Count == B.Count);
				}
			}
		}

		AActor* GetOwner() const { return Owner; }

		UDGSessionInventoryComponent* Session = nullptr;

	private:
		FAutomationTestBase& Test;
		FTestWorldWrapper World;
		AActor* Owner = nullptr;
		TStrongObjectPtr<UDGInventoryTestListener> Listener;
	};

	FDGSessionLoadoutEntry MakeLoadoutEntry(UDGItemData* Data, FDGItemInstanceId InstanceId, EDGEquipmentSlot Slot)
	{
		FDGSessionLoadoutEntry Entry;
		Entry.InstanceId = InstanceId;
		Entry.ItemData = Data;
		Entry.EntryLoadoutSlot = Slot;
		return Entry;
	}
}

// ---------------------------------------------------------------------------------------------
// S1: LoadoutItems ↔ LootItems, LootItems 내부 중복 InstanceId 거부
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGSessionRejectDuplicateInstanceIdTest, "Dungeon.Inventory.SessionInventory.RejectDuplicateInstanceId", TestFlags)
bool FDGSessionRejectDuplicateInstanceIdTest::RunTest(const FString& Parameters)
{
	FSessionFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const auto Weapon = MakeWeapon();
	const auto Armor = MakeArmor();
	const FDGItemInstanceId LoadoutWeaponId = FDGItemInstanceId::NewInstanceId();
	const FDGItemInstanceId LoadoutArmorId = FDGItemInstanceId::NewInstanceId();

	Fixture.Session->InitializeSessionInventory({
		MakeLoadoutEntry(Weapon.Get(), LoadoutWeaponId, EDGEquipmentSlot::MainWeapon),
		MakeLoadoutEntry(Armor.Get(), LoadoutArmorId, EDGEquipmentSlot::Armor) });
	TestEqual(TEXT("Initialize broadcast count"), Fixture.GetBroadcastCount(), 1);
	TestEqual(TEXT("Loadout count after Initialize"), Fixture.Session->GetLoadoutItems().Num(), 2);

	const FDGItemInstanceId LootId = FDGItemInstanceId::NewInstanceId();
	TestTrue(TEXT("Unique Instanced Loot accepted"), Fixture.AddInstancedLoot(Weapon.Get(), LootId));

	ExpectWarning(*this, TEXT("rejected duplicate InstanceId (InLoot=0 InLoadout=1)"), 2);
	ExpectWarning(*this, TEXT("rejected duplicate InstanceId (InLoot=1 InLoadout=0)"), 1);

	const FSessionFixture::FState Before = Fixture.Snapshot();
	Fixture.ResetBroadcastCount();

	// 같은 DA/다른 DA 모두 Loadout과 동일 InstanceId면 거부된다.
	TestFalse(TEXT("Loot duplicating Loadout weapon InstanceId rejected"), Fixture.AddInstancedLoot(Weapon.Get(), LoadoutWeaponId));
	TestFalse(TEXT("Loot duplicating Loadout armor InstanceId rejected"), Fixture.AddInstancedLoot(Armor.Get(), LoadoutArmorId));
	TestFalse(TEXT("Loot duplicating existing Loot InstanceId rejected"), Fixture.AddInstancedLoot(Armor.Get(), LootId));

	Fixture.TestUnchanged(TEXT("After duplicate rejects"), Before);
	TestEqual(TEXT("No broadcast on duplicate rejects"), Fixture.GetBroadcastCount(), 0);
	return true;
}

// ---------------------------------------------------------------------------------------------
// Instanced Loot Add/Remove 및 개체화 규칙
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGSessionInstancedLootRulesTest, "Dungeon.Inventory.SessionInventory.InstancedLootRules", TestFlags)
bool FDGSessionInstancedLootRulesTest::RunTest(const FString& Parameters)
{
	FSessionFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const auto Weapon = MakeWeapon();
	const auto Armor = MakeArmor();
	const auto Potion = MakeStackData(5);
	const FDGItemInstanceId LoadoutId = FDGItemInstanceId::NewInstanceId();
	Fixture.Session->InitializeSessionInventory({ MakeLoadoutEntry(Weapon.Get(), LoadoutId, EDGEquipmentSlot::MainWeapon) });

	const FDGItemInstanceId WeaponLootId = FDGItemInstanceId::NewInstanceId();
	const FDGItemInstanceId ArmorLootId = FDGItemInstanceId::NewInstanceId();
	Fixture.ResetBroadcastCount();
	TestTrue(TEXT("Weapon Loot accepted"), Fixture.AddInstancedLoot(Weapon.Get(), WeaponLootId));
	TestTrue(TEXT("Armor Loot accepted"), Fixture.AddInstancedLoot(Armor.Get(), ArmorLootId));
	TestEqual(TEXT("Broadcast per accepted Add"), Fixture.GetBroadcastCount(), 2);

	ExpectWarning(*this, TEXT("AddLootItem: rejected structurally inconsistent entry"), 2);
	ExpectWarning(*this, TEXT("AddLootItem: instanced entry with Count != 1"), 1);
	ExpectWarning(*this, TEXT("AddLootItem: rejected entry not matching expected instancing rule"), 2);
	ExpectWarning(*this, TEXT("RemoveInstancedLootItem: invalid InstanceId"), 1);
	ExpectWarning(*this, TEXT("RemoveInstancedLootItem: entry not found"), 2);

	const FSessionFixture::FState Before = Fixture.Snapshot();
	Fixture.ResetBroadcastCount();

	FDGSessionLootEntry NullData;
	NullData.InstanceId = FDGItemInstanceId::NewInstanceId();
	TestFalse(TEXT("Null ItemData rejected"), Fixture.Session->AddLootItem(NullData));

	FDGSessionLootEntry ZeroCount;
	ZeroCount.InstanceId = FDGItemInstanceId::NewInstanceId();
	ZeroCount.ItemData = Weapon.Get();
	ZeroCount.Count = 0;
	TestFalse(TEXT("Count 0 rejected"), Fixture.Session->AddLootItem(ZeroCount));

	FDGSessionLootEntry InstancedCountTwo;
	InstancedCountTwo.InstanceId = FDGItemInstanceId::NewInstanceId();
	InstancedCountTwo.ItemData = Weapon.Get();
	InstancedCountTwo.Count = 2;
	TestFalse(TEXT("Instanced Count 2 rejected"), Fixture.Session->AddLootItem(InstancedCountTwo));

	TestFalse(TEXT("Weapon without InstanceId rejected"), Fixture.AddStackLoot(Weapon.Get(), 1));
	TestFalse(TEXT("Consumable with InstanceId rejected"), Fixture.AddInstancedLoot(Potion.Get(), FDGItemInstanceId::NewInstanceId()));

	TestFalse(TEXT("Remove invalid InstanceId rejected"), Fixture.Session->RemoveInstancedLootItem(FDGItemInstanceId()));
	TestFalse(TEXT("Remove unknown InstanceId rejected"), Fixture.Session->RemoveInstancedLootItem(FDGItemInstanceId::NewInstanceId()));
	// Loadout(반입 장비)은 Loot 제거 API로 제거할 수 없다.
	TestFalse(TEXT("Remove Loadout InstanceId via Loot API rejected"), Fixture.Session->RemoveInstancedLootItem(LoadoutId));

	Fixture.TestUnchanged(TEXT("After rejects"), Before);
	TestEqual(TEXT("No broadcast on rejects"), Fixture.GetBroadcastCount(), 0);

	TestTrue(TEXT("Remove Weapon Loot succeeded"), Fixture.Session->RemoveInstancedLootItem(WeaponLootId));
	TestFalse(TEXT("Removed Weapon Loot gone"), Fixture.LootHas(WeaponLootId));
	TestTrue(TEXT("Armor Loot kept"), Fixture.LootHas(ArmorLootId));
	TestEqual(TEXT("Loot count after Remove"), Fixture.Session->GetLootItems().Num(), 1);
	TestEqual(TEXT("Loadout untouched by Loot Remove"), Fixture.Session->GetLoadoutItems().Num(), 1);
	TestEqual(TEXT("Broadcast on Remove"), Fixture.GetBroadcastCount(), 1);
	return true;
}

// ---------------------------------------------------------------------------------------------
// Stack Loot 병합 / MaxStackCount / int32 overflow / 제거 경계값
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGSessionStackLootRulesTest, "Dungeon.Inventory.SessionInventory.StackLootRules", TestFlags)
bool FDGSessionStackLootRulesTest::RunTest(const FString& Parameters)
{
	FSessionFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const auto Potion = MakeStackData(5);
	const auto Ore = MakeStackData(5);
	const auto Gold = MakeStackData(TNumericLimits<int32>::Max());
	const auto Missing = MakeStackData(5);

	TestTrue(TEXT("New stack 3 accepted"), Fixture.AddStackLoot(Potion.Get(), 3));
	TestTrue(TEXT("Merge 2 up to Max accepted"), Fixture.AddStackLoot(Potion.Get(), 2));
	TestEqual(TEXT("Merged stack count"), Fixture.GetStackCount(Potion.Get()), 5);
	TestTrue(TEXT("Huge stack Max-1 accepted"), Fixture.AddStackLoot(Gold.Get(), TNumericLimits<int32>::Max() - 1));
	TestEqual(TEXT("Stack entries (merged into one)"), Fixture.Session->GetLootItems().Num(), 2);
	TestEqual(TEXT("Broadcast per accepted Add"), Fixture.GetBroadcastCount(), 3);

	ExpectWarning(*this, TEXT("AddLootItem: rejected stack merge exceeding MaxStackCount"), 2);
	ExpectWarning(*this, TEXT("AddLootItem: rejected new stack exceeding MaxStackCount"), 1);
	ExpectWarning(*this, TEXT("RemoveStackLootItem: invalid Count"), 2);
	ExpectWarning(*this, TEXT("RemoveStackLootItem: requested Count (6) exceeds owned Count (5)"), 1);
	ExpectWarning(*this, TEXT("RemoveStackLootItem: stack not found"), 1);

	const FSessionFixture::FState Before = Fixture.Snapshot();
	Fixture.ResetBroadcastCount();

	TestFalse(TEXT("Merge 5 + 1 > 5 rejected"), Fixture.AddStackLoot(Potion.Get(), 1));
	// (Max-1) + 2는 int32 overflow가 나는 조합 — 덧셈 전 남은 용량 비교로 거부되어야 한다.
	TestFalse(TEXT("Merge overflowing int32 rejected"), Fixture.AddStackLoot(Gold.Get(), 2));
	TestFalse(TEXT("New stack 6 > 5 rejected"), Fixture.AddStackLoot(Ore.Get(), 6));
	TestFalse(TEXT("Remove Count 0 rejected"), Fixture.Session->RemoveStackLootItem(Potion.Get(), 0));
	TestFalse(TEXT("Remove Count -1 rejected"), Fixture.Session->RemoveStackLootItem(Potion.Get(), -1));
	TestFalse(TEXT("Remove 6 > owned 5 rejected"), Fixture.Session->RemoveStackLootItem(Potion.Get(), 6));
	TestFalse(TEXT("Remove missing stack rejected"), Fixture.Session->RemoveStackLootItem(Missing.Get(), 1));

	Fixture.TestUnchanged(TEXT("After rejects"), Before);
	TestEqual(TEXT("No broadcast on rejects"), Fixture.GetBroadcastCount(), 0);

	TestTrue(TEXT("Partial Remove 2 succeeded"), Fixture.Session->RemoveStackLootItem(Potion.Get(), 2));
	TestEqual(TEXT("Stack count after partial Remove"), Fixture.GetStackCount(Potion.Get()), 3);
	TestTrue(TEXT("Remove remaining 3 succeeded"), Fixture.Session->RemoveStackLootItem(Potion.Get(), 3));
	TestEqual(TEXT("Loot entries after stack reaches 0"), Fixture.Session->GetLootItems().Num(), 1);
	TestEqual(TEXT("Remaining stack is Gold"), Fixture.GetStackCount(Gold.Get()), TNumericLimits<int32>::Max() - 1);
	TestEqual(TEXT("Broadcast per accepted Remove"), Fixture.GetBroadcastCount(), 2);
	return true;
}

// ---------------------------------------------------------------------------------------------
// S2: Debug_InitializeTestLoadout 장비 분류/슬롯 검증
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGSessionDebugInitializeLoadoutTest, "Dungeon.Inventory.SessionInventory.DebugInitializeTestLoadout", TestFlags)
bool FDGSessionDebugInitializeLoadoutTest::RunTest(const FString& Parameters)
{
	FSessionFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const auto Weapon = MakeWeapon();
	const auto Armor = MakeArmor();
	const auto Accessory = MakeAccessory();
	const auto Potion = MakeStackData(5);
	// 클래스와 분류가 어긋난 DA(UDGWeaponData + Armor).
	const auto MismatchedWeapon = MakeEquipmentData<UDGWeaponData>(EDGEquipmentCategory::Armor, EDGItemType::Weapon);

	struct FValidCase { UDGEquipmentData* Data; EDGEquipmentSlot Slot; const TCHAR* What; };
	const FValidCase ValidCases[] = {
		{ Weapon.Get(), EDGEquipmentSlot::MainWeapon, TEXT("Weapon -> MainWeapon") },
		{ Weapon.Get(), EDGEquipmentSlot::SubWeapon, TEXT("Weapon -> SubWeapon") },
		{ Armor.Get(), EDGEquipmentSlot::Armor, TEXT("Armor -> Armor") },
		{ Accessory.Get(), EDGEquipmentSlot::Accessory, TEXT("Accessory -> Accessory") },
	};

	FDGItemInstanceId LastId;
	for (const FValidCase& Case : ValidCases)
	{
		// 초기화가 Loot을 비우는지 확인하기 위해 매번 Loot 1개를 먼저 넣는다.
		TestTrue(FString::Printf(TEXT("%s: pre-Loot added"), Case.What), Fixture.AddStackLoot(Potion.Get(), 1));
		Fixture.ResetBroadcastCount();

		LastId = Fixture.Session->Debug_InitializeTestLoadout(Case.Data, Case.Slot);
		if (!TestTrue(FString::Printf(TEXT("%s: valid InstanceId returned"), Case.What), LastId.HasInstanceId()))
		{
			continue;
		}

		const TArray<FDGSessionLoadoutEntry>& Loadout = Fixture.Session->GetLoadoutItems();
		if (TestEqual(FString::Printf(TEXT("%s: Loadout count"), Case.What), Loadout.Num(), 1))
		{
			TestTrue(FString::Printf(TEXT("%s: Loadout InstanceId"), Case.What), Loadout[0].InstanceId == LastId);
			TestTrue(FString::Printf(TEXT("%s: Loadout ItemData"), Case.What), Loadout[0].ItemData == TSoftObjectPtr<UDGItemData>(Case.Data));
			TestEqual(FString::Printf(TEXT("%s: EntryLoadoutSlot"), Case.What), Loadout[0].EntryLoadoutSlot, Case.Slot);
		}
		TestEqual(FString::Printf(TEXT("%s: Loot cleared"), Case.What), Fixture.Session->GetLootItems().Num(), 0);
		TestEqual(FString::Printf(TEXT("%s: broadcast count"), Case.What), Fixture.GetBroadcastCount(), 1);
	}

	ExpectWarning(*this, TEXT("Debug_InitializeTestLoadout: EquipmentCategory"), 3);
	ExpectWarning(*this, TEXT("Debug_InitializeTestLoadout: ItemData is not valid equipment"), 2);
	ExpectWarning(*this, TEXT("Debug_InitializeTestLoadout: ItemData not set"), 1);
	ExpectWarning(*this, TEXT("rejected duplicate InstanceId (InLoot=0 InLoadout=1)"), 1);

	TestTrue(TEXT("Loot added before rejects"), Fixture.AddStackLoot(Potion.Get(), 1));
	const FSessionFixture::FState Before = Fixture.Snapshot();
	Fixture.ResetBroadcastCount();

	TestFalse(TEXT("Weapon -> Armor rejected"), Fixture.Session->Debug_InitializeTestLoadout(Weapon.Get(), EDGEquipmentSlot::Armor).HasInstanceId());
	TestFalse(TEXT("Armor -> MainWeapon rejected"), Fixture.Session->Debug_InitializeTestLoadout(Armor.Get(), EDGEquipmentSlot::MainWeapon).HasInstanceId());
	TestFalse(TEXT("TargetSlot None rejected"), Fixture.Session->Debug_InitializeTestLoadout(Weapon.Get(), EDGEquipmentSlot::None).HasInstanceId());
	TestFalse(TEXT("Consumable rejected"), Fixture.Session->Debug_InitializeTestLoadout(Potion.Get(), EDGEquipmentSlot::MainWeapon).HasInstanceId());
	TestFalse(TEXT("Category/class mismatch rejected"), Fixture.Session->Debug_InitializeTestLoadout(MismatchedWeapon.Get(), EDGEquipmentSlot::Armor).HasInstanceId());
	TestFalse(TEXT("Null ItemData rejected"), Fixture.Session->Debug_InitializeTestLoadout(TSoftObjectPtr<UDGItemData>(), EDGEquipmentSlot::MainWeapon).HasInstanceId());

	// S1 Debug 경로: 반환된 Loadout InstanceId로 Loot 추가는 거부된다.
	TestFalse(TEXT("Debug Loot with Loadout InstanceId rejected"), Fixture.Session->Debug_AddTestInstancedLootWithId(Accessory.Get(), LastId));

	Fixture.TestUnchanged(TEXT("After rejects (previous Loadout and Loot kept)"), Before);
	TestEqual(TEXT("No broadcast on rejects"), Fixture.GetBroadcastCount(), 0);
	return true;
}

// ---------------------------------------------------------------------------------------------
// 단일 프로세스 서버 권한 분기: Role을 SimulatedProxy로 바꿔 HasAuthority() 분기만 검증한다.
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGSessionRejectWithoutAuthorityTest, "Dungeon.Inventory.SessionInventory.RejectWithoutAuthority", TestFlags)
bool FDGSessionRejectWithoutAuthorityTest::RunTest(const FString& Parameters)
{
	FSessionFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const auto Weapon = MakeWeapon();
	const auto Armor = MakeArmor();
	const auto Potion = MakeStackData(5);
	const FDGItemInstanceId LoadoutId = FDGItemInstanceId::NewInstanceId();
	const FDGItemInstanceId LootId = FDGItemInstanceId::NewInstanceId();

	Fixture.Session->InitializeSessionInventory({ MakeLoadoutEntry(Weapon.Get(), LoadoutId, EDGEquipmentSlot::MainWeapon) });
	TestTrue(TEXT("Fixture Instanced Loot"), Fixture.AddInstancedLoot(Armor.Get(), LootId));
	TestTrue(TEXT("Fixture Stack Loot"), Fixture.AddStackLoot(Potion.Get(), 3));

	const FSessionFixture::FState Before = Fixture.Snapshot();
	Fixture.ResetBroadcastCount();

	const TCHAR* const RejectedFunctions[] = {
		TEXT("] InitializeSessionInventory: called without authority"),
		TEXT("] ResetSessionInventory: called without authority"),
		TEXT("] AddLootItem: called without authority"),
		TEXT("] RemoveInstancedLootItem: called without authority"),
		TEXT("] RemoveStackLootItem: called without authority"),
		TEXT("] Debug_InitializeTestLoadout: called without authority"),
		TEXT("] Debug_AddTestInstancedLoot: called without authority"),
		TEXT("] Debug_AddTestInstancedLootWithId: called without authority"),
		TEXT("] Debug_AddTestStackLoot: called without authority"),
	};
	for (const TCHAR* Message : RejectedFunctions)
	{
		ExpectWarning(*this, Message);
	}

	AActor* Owner = Fixture.GetOwner();
	Owner->SetRole(ROLE_SimulatedProxy);
	TestFalse(TEXT("Owner has no authority"), Owner->HasAuthority());

	Fixture.Session->InitializeSessionInventory({ MakeLoadoutEntry(Armor.Get(), FDGItemInstanceId::NewInstanceId(), EDGEquipmentSlot::Armor) });
	Fixture.Session->ResetSessionInventory();
	TestFalse(TEXT("AddLootItem rejected"), Fixture.AddInstancedLoot(Weapon.Get(), FDGItemInstanceId::NewInstanceId()));
	TestFalse(TEXT("RemoveInstancedLootItem rejected"), Fixture.Session->RemoveInstancedLootItem(LootId));
	TestFalse(TEXT("RemoveStackLootItem rejected"), Fixture.Session->RemoveStackLootItem(Potion.Get(), 1));
	TestFalse(TEXT("Debug_InitializeTestLoadout rejected"), Fixture.Session->Debug_InitializeTestLoadout(Weapon.Get(), EDGEquipmentSlot::MainWeapon).HasInstanceId());
	TestFalse(TEXT("Debug_AddTestInstancedLoot rejected"), Fixture.Session->Debug_AddTestInstancedLoot(Weapon.Get()).HasInstanceId());
	TestFalse(TEXT("Debug_AddTestInstancedLootWithId rejected"), Fixture.Session->Debug_AddTestInstancedLootWithId(Weapon.Get(), FDGItemInstanceId::NewInstanceId()));
	TestFalse(TEXT("Debug_AddTestStackLoot rejected"), Fixture.Session->Debug_AddTestStackLoot(Potion.Get(), 1));

	Owner->SetRole(ROLE_Authority);

	Fixture.TestUnchanged(TEXT("After unauthorized calls"), Before);
	TestEqual(TEXT("No broadcast on unauthorized calls"), Fixture.GetBroadcastCount(), 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
