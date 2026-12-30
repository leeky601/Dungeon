// E1: EquipmentComponent 단일 프로세스 회귀 테스트(장착 검증 순서/불변식, 투영 정합성, 실제 변경 기준 Broadcast,
// Role 기반 서버 권한 분기). Production API만 호출한다. 실제 네트워크 복제(OwnerOnly/공개)는 DGEquipmentNetworkTests.cpp 범위다.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "DGInventoryTestFixture.h"
#include "Features/Equipment/DGEquipmentComponent.h"
#include "Features/Inventory/DGSessionInventoryComponent.h"

using namespace DGInventoryTests;

namespace DGEquipmentTests
{
	// 테스트 1개 분량의 독립 환경: Test World + 서버 권한 Owner Actor + SessionInventory + Equipment + Delegate별 수신자.
	// ADGPlayerState와 같은 형제 구성을 Owner Actor 위에 만든다(EquipmentComponent는 Owner에서 SessionInventory를 찾는다).
	class FEquipmentFixture
	{
	public:
		struct FState
		{
			TArray<FDGItemInstanceId> Ids;
			TArray<FDGWeaponVisualEntry> Visuals;
			TArray<FDGSessionLoadoutEntry> Loadout;
			TArray<FDGSessionLootEntry> Loot;
		};

		explicit FEquipmentFixture(FAutomationTestBase& InTest) : Test(InTest) {}

		~FEquipmentFixture()
		{
			if (Equipment && EquipmentListener && VisualsListener)
			{
				Equipment->OnEquipmentChanged.RemoveAll(EquipmentListener.Get());
				Equipment->OnWeaponVisualsChanged.RemoveAll(VisualsListener.Get());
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
			Equipment = NewObject<UDGEquipmentComponent>(Owner, TEXT("EquipmentComponent"));
			Equipment->RegisterComponent();

			EquipmentListener.Reset(NewObject<UDGInventoryTestListener>(GetTransientPackage()));
			VisualsListener.Reset(NewObject<UDGInventoryTestListener>(GetTransientPackage()));
			Equipment->OnEquipmentChanged.AddDynamic(EquipmentListener.Get(), &UDGInventoryTestListener::HandleChanged);
			Equipment->OnWeaponVisualsChanged.AddDynamic(VisualsListener.Get(), &UDGInventoryTestListener::HandleChanged);

			return Test.TestTrue(TEXT("Owner has authority"), Owner->HasAuthority());
		}

		static FDGSessionLoadoutEntry MakeEntry(UDGItemData* Data, EDGEquipmentSlot Slot, FDGItemInstanceId Id = FDGItemInstanceId::NewInstanceId())
		{
			FDGSessionLoadoutEntry Entry;
			Entry.InstanceId = Id;
			Entry.ItemData = Data;
			Entry.EntryLoadoutSlot = Slot;
			return Entry;
		}

		void ResetCounts() { EquipmentListener->BroadcastCount = 0; VisualsListener->BroadcastCount = 0; }
		void TestCounts(const TCHAR* What, int32 ExpectedEquipment, int32 ExpectedVisuals) const
		{
			Test.TestEqual(FString::Printf(TEXT("%s: OnEquipmentChanged count"), What), EquipmentListener->BroadcastCount, ExpectedEquipment);
			Test.TestEqual(FString::Printf(TEXT("%s: OnWeaponVisualsChanged count"), What), VisualsListener->BroadcastCount, ExpectedVisuals);
		}

		FState Snapshot() const
		{
			return { Equipment->GetEquippedInstanceIds(), Equipment->GetWeaponVisuals(), Session->GetLoadoutItems(), Session->GetLootItems() };
		}

		// 실패/no-op 후 장착 투영과 SessionInventory가 이전과 동일한지 확인한다(SlotRecords는 FindEquippedInstanceId로 별도 확인).
		void TestUnchanged(const TCHAR* What, const FState& Before) const
		{
			Test.TestTrue(FString::Printf(TEXT("%s: EquippedInstanceIds unchanged"), What), Equipment->GetEquippedInstanceIds() == Before.Ids);
			Test.TestTrue(FString::Printf(TEXT("%s: WeaponVisuals unchanged"), What), Equipment->GetWeaponVisuals() == Before.Visuals);

			const TArray<FDGSessionLoadoutEntry>& Loadout = Session->GetLoadoutItems();
			bool bLoadoutSame = Loadout.Num() == Before.Loadout.Num();
			for (int32 Index = 0; bLoadoutSame && Index < Loadout.Num(); ++Index)
			{
				bLoadoutSame = Loadout[Index].InstanceId == Before.Loadout[Index].InstanceId && Loadout[Index].ItemData == Before.Loadout[Index].ItemData
					&& Loadout[Index].EntryLoadoutSlot == Before.Loadout[Index].EntryLoadoutSlot;
			}
			Test.TestTrue(FString::Printf(TEXT("%s: LoadoutItems unchanged"), What), bLoadoutSame);
			Test.TestEqual(FString::Printf(TEXT("%s: LootItems count unchanged"), What), Session->GetLootItems().Num(), Before.Loot.Num());
		}

		// 서버 원천(SlotRecords)의 슬롯 점유를 서버 전용 조회로 확인한다. Expected가 무효 Id면 빈 슬롯을 기대한다.
		void TestSlot(const TCHAR* What, EDGEquipmentSlot Slot, FDGItemInstanceId Expected) const
		{
			FDGItemInstanceId Found;
			const bool bFound = Equipment->FindEquippedInstanceId(Slot, Found);
			if (Expected.HasInstanceId())
			{
				Test.TestTrue(FString::Printf(TEXT("%s: slot occupied"), What), bFound);
				Test.TestTrue(FString::Printf(TEXT("%s: slot occupant"), What), Found == Expected);
			}
			else
			{
				Test.TestFalse(FString::Printf(TEXT("%s: slot empty"), What), bFound);
			}
		}

		// 투영 정합성: EquippedInstanceIds == 기대 순서, WeaponVisuals == 기대 무기 슬롯/DA.
		void TestProjections(const TCHAR* What, const TArray<FDGItemInstanceId>& ExpectedIds, const TArray<FDGWeaponVisualEntry>& ExpectedVisuals) const
		{
			Test.TestTrue(FString::Printf(TEXT("%s: EquippedInstanceIds"), What), Equipment->GetEquippedInstanceIds() == ExpectedIds);
			Test.TestTrue(FString::Printf(TEXT("%s: WeaponVisuals"), What), Equipment->GetWeaponVisuals() == ExpectedVisuals);
			for (const FDGItemInstanceId& Id : ExpectedIds)
			{
				Test.TestTrue(FString::Printf(TEXT("%s: IsEquipped"), What), Equipment->IsEquipped(Id));
			}
		}

		static FDGWeaponVisualEntry Visual(EDGEquipmentSlot Slot, UDGWeaponData* Data)
		{
			FDGWeaponVisualEntry Entry;
			Entry.Slot = Slot;
			Entry.WeaponData = Data;
			return Entry;
		}

		AActor* GetOwner() const { return Owner; }

		UDGSessionInventoryComponent* Session = nullptr;
		UDGEquipmentComponent* Equipment = nullptr;

	private:
		FAutomationTestBase& Test;
		FTestWorldWrapper World;
		AActor* Owner = nullptr;
		TStrongObjectPtr<UDGInventoryTestListener> EquipmentListener;
		TStrongObjectPtr<UDGInventoryTestListener> VisualsListener;
	};
}

using namespace DGEquipmentTests;

// ---------------------------------------------------------------------------------------------
// 4슬롯 정상 장착(같은 DA의 서로 다른 Id를 Main/Sub에 동시 장착), 장착 순서와 무관한 슬롯 순서 투영,
// Armor/Accessory 변경 시 외형 Delegate 미호출.
// ---------------------------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGEquipmentEquipAllSlotsTest, "Dungeon.Equipment.EquipFromLoadout.AllSlotsAndProjections", TestFlags)
bool FDGEquipmentEquipAllSlotsTest::RunTest(const FString& Parameters)
{
	FEquipmentFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	TStrongObjectPtr<UDGWeaponData> Weapon = MakeWeapon();
	TStrongObjectPtr<UDGEquipmentData> Armor = MakeArmor();
	TStrongObjectPtr<UDGEquipmentData> Accessory = MakeAccessory();

	const FDGSessionLoadoutEntry Main = FEquipmentFixture::MakeEntry(Weapon.Get(), EDGEquipmentSlot::MainWeapon);
	const FDGSessionLoadoutEntry Sub = FEquipmentFixture::MakeEntry(Weapon.Get(), EDGEquipmentSlot::SubWeapon);
	const FDGSessionLoadoutEntry Arm = FEquipmentFixture::MakeEntry(Armor.Get(), EDGEquipmentSlot::Armor);
	const FDGSessionLoadoutEntry Acc = FEquipmentFixture::MakeEntry(Accessory.Get(), EDGEquipmentSlot::Accessory);
	Fixture.Session->InitializeSessionInventory({ Main, Sub, Arm, Acc });

	const FEquipmentFixture::FState InventoryBefore = Fixture.Snapshot();
	Fixture.ResetCounts();

	// 장착 순서를 슬롯 순서와 다르게 해 투영 정렬을 확인한다.
	TestTrue(TEXT("Equip Armor"), Fixture.Equipment->EquipFromLoadout(Arm.InstanceId));
	Fixture.TestCounts(TEXT("Armor"), 1, 0);
	Fixture.TestProjections(TEXT("Armor"), { Arm.InstanceId }, {});

	TestTrue(TEXT("Equip SubWeapon"), Fixture.Equipment->EquipFromLoadout(Sub.InstanceId));
	Fixture.TestCounts(TEXT("Sub"), 2, 1);
	Fixture.TestProjections(TEXT("Sub"), { Sub.InstanceId, Arm.InstanceId }, { FEquipmentFixture::Visual(EDGEquipmentSlot::SubWeapon, Weapon.Get()) });

	TestTrue(TEXT("Equip Accessory"), Fixture.Equipment->EquipFromLoadout(Acc.InstanceId));
	Fixture.TestCounts(TEXT("Accessory"), 3, 1);

	TestTrue(TEXT("Equip MainWeapon (same DA, different InstanceId)"), Fixture.Equipment->EquipFromLoadout(Main.InstanceId));
	Fixture.TestCounts(TEXT("Main"), 4, 2);

	Fixture.TestProjections(TEXT("All slots"),
		{ Main.InstanceId, Sub.InstanceId, Arm.InstanceId, Acc.InstanceId },
		{ FEquipmentFixture::Visual(EDGEquipmentSlot::MainWeapon, Weapon.Get()), FEquipmentFixture::Visual(EDGEquipmentSlot::SubWeapon, Weapon.Get()) });
	Fixture.TestSlot(TEXT("MainWeapon"), EDGEquipmentSlot::MainWeapon, Main.InstanceId);
	Fixture.TestSlot(TEXT("SubWeapon"), EDGEquipmentSlot::SubWeapon, Sub.InstanceId);
	Fixture.TestSlot(TEXT("Armor"), EDGEquipmentSlot::Armor, Arm.InstanceId);
	Fixture.TestSlot(TEXT("Accessory"), EDGEquipmentSlot::Accessory, Acc.InstanceId);
	TestFalse(TEXT("FindEquippedInstanceId(None) is false"), [&Fixture]() { FDGItemInstanceId Id; return Fixture.Equipment->FindEquippedInstanceId(EDGEquipmentSlot::None, Id); }());
	TestFalse(TEXT("IsEquipped(invalid Id) is false"), Fixture.Equipment->IsEquipped(FDGItemInstanceId()));

	// EquipmentComponent는 SessionInventory를 변경하지 않는다.
	const TArray<FDGSessionLoadoutEntry>& Loadout = Fixture.Session->GetLoadoutItems();
	TestEqual(TEXT("LoadoutItems count unchanged"), Loadout.Num(), InventoryBefore.Loadout.Num());
	TestEqual(TEXT("LootItems still empty"), Fixture.Session->GetLootItems().Num(), 0);
	return true;
}

// ---------------------------------------------------------------------------------------------
// 장착 거부: 무효 Id, Loadout에 없는 Id, LootItems Id, 슬롯 None, 미로드 DA, 비장비/분류 불일치 DA, 슬롯 호환 불일치.
// 실패 시 장착 상태/투영/SessionInventory/Delegate 불변.
// ---------------------------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGEquipmentRejectInvalidTargetsTest, "Dungeon.Equipment.EquipFromLoadout.RejectInvalidTargets", TestFlags)
bool FDGEquipmentRejectInvalidTargetsTest::RunTest(const FString& Parameters)
{
	FEquipmentFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	TStrongObjectPtr<UDGWeaponData> Weapon = MakeWeapon();
	TStrongObjectPtr<UDGEquipmentData> Armor = MakeArmor();
	TStrongObjectPtr<UDGItemData> Potion = MakeStackData(5);
	// 분류 정합성 위반: Weapon 분류의 비-WeaponData, Armor 분류의 WeaponData.
	TStrongObjectPtr<UDGEquipmentData> FakeWeapon = MakeEquipmentData<UDGEquipmentData>(EDGEquipmentCategory::Weapon, EDGItemType::Equipment);
	TStrongObjectPtr<UDGWeaponData> ArmorCategoryWeapon = MakeEquipmentData<UDGWeaponData>(EDGEquipmentCategory::Armor, EDGItemType::Weapon);

	// 존재하지 않는 경로의 Soft 참조 = 미로드 상태(Get() == nullptr). 강제 로드하지 않으므로 거부되어야 한다.
	FDGSessionLoadoutEntry Unloaded;
	Unloaded.InstanceId = FDGItemInstanceId::NewInstanceId();
	Unloaded.ItemData = TSoftObjectPtr<UDGItemData>(FSoftObjectPath(TEXT("/Game/Dungeon/Item/DA_DGNotLoaded.DA_DGNotLoaded")));
	Unloaded.EntryLoadoutSlot = EDGEquipmentSlot::MainWeapon;

	const FDGSessionLoadoutEntry Valid = FEquipmentFixture::MakeEntry(Weapon.Get(), EDGEquipmentSlot::SubWeapon);
	const FDGSessionLoadoutEntry NoSlot = FEquipmentFixture::MakeEntry(Weapon.Get(), EDGEquipmentSlot::None);
	const FDGSessionLoadoutEntry NotEquipment = FEquipmentFixture::MakeEntry(Potion.Get(), EDGEquipmentSlot::Accessory);
	const FDGSessionLoadoutEntry Fake = FEquipmentFixture::MakeEntry(FakeWeapon.Get(), EDGEquipmentSlot::MainWeapon);
	const FDGSessionLoadoutEntry Mismatch = FEquipmentFixture::MakeEntry(ArmorCategoryWeapon.Get(), EDGEquipmentSlot::Armor);
	const FDGSessionLoadoutEntry WrongSlot = FEquipmentFixture::MakeEntry(Armor.Get(), EDGEquipmentSlot::MainWeapon);
	Fixture.Session->InitializeSessionInventory({ Valid, NoSlot, NotEquipment, Fake, Mismatch, WrongSlot, Unloaded });

	const FDGItemInstanceId LootId = FDGItemInstanceId::NewInstanceId();
	FDGSessionLootEntry Loot;
	Loot.InstanceId = LootId;
	Loot.ItemData = Weapon.Get();
	Loot.Count = 1;
	TestTrue(TEXT("Fixture AddLootItem"), Fixture.Session->AddLootItem(Loot));

	// 기존 장착 상태가 실패에 영향받지 않는지 보기 위해 정상 장착 1개를 먼저 둔다.
	TestTrue(TEXT("Equip valid SubWeapon"), Fixture.Equipment->EquipFromLoadout(Valid.InstanceId));
	const FEquipmentFixture::FState Before = Fixture.Snapshot();
	Fixture.ResetCounts();

	ExpectWarning(*this, TEXT("EquipFromLoadout: invalid InstanceId"), 1);
	ExpectWarning(*this, TEXT("EquipFromLoadout: InstanceId not in LoadoutItems"), 2);
	ExpectWarning(*this, TEXT("EquipFromLoadout: Loadout entry has no slot"), 1);
	ExpectWarning(*this, TEXT("EquipFromLoadout: ItemData not loaded"), 1);
	ExpectWarning(*this, TEXT("EquipFromLoadout: ItemData is not valid equipment"), 3);
	ExpectWarning(*this, TEXT("EquipFromLoadout: EquipmentCategory EDGEquipmentCategory::Armor is not compatible with slot EDGEquipmentSlot::MainWeapon"), 1);

	TestFalse(TEXT("Invalid InstanceId rejected"), Fixture.Equipment->EquipFromLoadout(FDGItemInstanceId()));
	TestFalse(TEXT("Unknown InstanceId rejected"), Fixture.Equipment->EquipFromLoadout(FDGItemInstanceId::NewInstanceId()));
	TestFalse(TEXT("LootItems InstanceId rejected"), Fixture.Equipment->EquipFromLoadout(LootId));
	TestFalse(TEXT("Slot None rejected"), Fixture.Equipment->EquipFromLoadout(NoSlot.InstanceId));
	TestFalse(TEXT("Unloaded ItemData rejected"), Fixture.Equipment->EquipFromLoadout(Unloaded.InstanceId));
	TestFalse(TEXT("Non-equipment ItemData rejected"), Fixture.Equipment->EquipFromLoadout(NotEquipment.InstanceId));
	TestFalse(TEXT("Weapon category on non-WeaponData rejected"), Fixture.Equipment->EquipFromLoadout(Fake.InstanceId));
	TestFalse(TEXT("WeaponData with Armor category rejected"), Fixture.Equipment->EquipFromLoadout(Mismatch.InstanceId));
	TestFalse(TEXT("Armor in MainWeapon slot rejected"), Fixture.Equipment->EquipFromLoadout(WrongSlot.InstanceId));

	TestTrue(TEXT("Unloaded ItemData was not force-loaded"), Unloaded.ItemData.Get() == nullptr);
	Fixture.TestUnchanged(TEXT("After rejected equips"), Before);
	Fixture.TestSlot(TEXT("SubWeapon kept"), EDGEquipmentSlot::SubWeapon, Valid.InstanceId);
	Fixture.TestSlot(TEXT("MainWeapon empty"), EDGEquipmentSlot::MainWeapon, FDGItemInstanceId());
	Fixture.TestSlot(TEXT("Armor empty"), EDGEquipmentSlot::Armor, FDGItemInstanceId());
	Fixture.TestSlot(TEXT("Accessory empty"), EDGEquipmentSlot::Accessory, FDGItemInstanceId());
	Fixture.TestCounts(TEXT("After rejected equips"), 0, 0);
	return true;
}

// ---------------------------------------------------------------------------------------------
// 같은 장착 no-op, 다른 Id가 점유한 슬롯 교체 거부, 이미 다른 슬롯에 장착된 Id 거부(슬롯/InstanceId 중복 금지).
// ---------------------------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGEquipmentNoOpAndOccupiedTest, "Dungeon.Equipment.EquipFromLoadout.NoOpAndOccupiedSlot", TestFlags)
bool FDGEquipmentNoOpAndOccupiedTest::RunTest(const FString& Parameters)
{
	FEquipmentFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	TStrongObjectPtr<UDGWeaponData> Weapon = MakeWeapon();

	// InitializeSessionInventory는 입력을 검증하지 않으므로(Hub 검증 결과를 신뢰) 같은 슬롯 Entry 2개를 둘 수 있다 —
	// EquipmentComponent가 자체적으로 슬롯 중복을 막는지 확인한다.
	const FDGSessionLoadoutEntry W1 = FEquipmentFixture::MakeEntry(Weapon.Get(), EDGEquipmentSlot::MainWeapon);
	const FDGSessionLoadoutEntry W2 = FEquipmentFixture::MakeEntry(Weapon.Get(), EDGEquipmentSlot::MainWeapon);
	Fixture.Session->InitializeSessionInventory({ W1, W2 });

	Fixture.ResetCounts();
	TestTrue(TEXT("Equip W1"), Fixture.Equipment->EquipFromLoadout(W1.InstanceId));
	Fixture.TestCounts(TEXT("W1 equipped"), 1, 1);

	FEquipmentFixture::FState Before = Fixture.Snapshot();
	TestTrue(TEXT("Same equip is no-op success"), Fixture.Equipment->EquipFromLoadout(W1.InstanceId));
	Fixture.TestUnchanged(TEXT("After no-op"), Before);
	Fixture.TestCounts(TEXT("After no-op"), 1, 1);

	ExpectWarning(*this, TEXT("EquipFromLoadout: slot EDGEquipmentSlot::MainWeapon occupied by another item"), 1);
	ExpectWarning(*this, TEXT("EquipFromLoadout: InstanceId already equipped in another slot (EDGEquipmentSlot::MainWeapon)"), 1);

	TestFalse(TEXT("Occupied slot is not replaced"), Fixture.Equipment->EquipFromLoadout(W2.InstanceId));
	Fixture.TestUnchanged(TEXT("After occupied rejection"), Before);
	Fixture.TestSlot(TEXT("MainWeapon keeps W1"), EDGEquipmentSlot::MainWeapon, W1.InstanceId);

	// 장착 이후 Loadout의 반입 슬롯이 바뀐 경우(정상 흐름에서는 없음): 같은 Id를 두 슬롯에 두지 않는다.
	Fixture.Session->InitializeSessionInventory({ FEquipmentFixture::MakeEntry(Weapon.Get(), EDGEquipmentSlot::SubWeapon, W1.InstanceId) });
	Before = Fixture.Snapshot();
	TestFalse(TEXT("Same Id in another slot rejected"), Fixture.Equipment->EquipFromLoadout(W1.InstanceId));
	Fixture.TestUnchanged(TEXT("After duplicate Id rejection"), Before);
	Fixture.TestSlot(TEXT("SubWeapon empty"), EDGEquipmentSlot::SubWeapon, FDGItemInstanceId());
	Fixture.TestCounts(TEXT("After rejections"), 1, 1);
	return true;
}

// ---------------------------------------------------------------------------------------------
// 시스템 주도 해제와 Reset: 실제 변경 기준 Broadcast(Armor 해제는 외형 Delegate 없음), 미장착/무효 Id 실패,
// 빈 상태 Reset 무변경, Reset 후 재장착.
// ---------------------------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGEquipmentUnequipAndResetTest, "Dungeon.Equipment.UnequipAndReset", TestFlags)
bool FDGEquipmentUnequipAndResetTest::RunTest(const FString& Parameters)
{
	FEquipmentFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	TStrongObjectPtr<UDGWeaponData> Weapon = MakeWeapon();
	TStrongObjectPtr<UDGEquipmentData> Armor = MakeArmor();
	TStrongObjectPtr<UDGEquipmentData> Accessory = MakeAccessory();

	const FDGSessionLoadoutEntry Main = FEquipmentFixture::MakeEntry(Weapon.Get(), EDGEquipmentSlot::MainWeapon);
	const FDGSessionLoadoutEntry Sub = FEquipmentFixture::MakeEntry(Weapon.Get(), EDGEquipmentSlot::SubWeapon);
	const FDGSessionLoadoutEntry Arm = FEquipmentFixture::MakeEntry(Armor.Get(), EDGEquipmentSlot::Armor);
	const FDGSessionLoadoutEntry Acc = FEquipmentFixture::MakeEntry(Accessory.Get(), EDGEquipmentSlot::Accessory);
	Fixture.Session->InitializeSessionInventory({ Main, Sub, Arm, Acc });
	for (const FDGSessionLoadoutEntry* Entry : { &Main, &Sub, &Arm, &Acc })
	{
		TestTrue(TEXT("Fixture equip"), Fixture.Equipment->EquipFromLoadout(Entry->InstanceId));
	}

	const FDGWeaponVisualEntry MainVisual = FEquipmentFixture::Visual(EDGEquipmentSlot::MainWeapon, Weapon.Get());
	const FDGWeaponVisualEntry SubVisual = FEquipmentFixture::Visual(EDGEquipmentSlot::SubWeapon, Weapon.Get());

	Fixture.ResetCounts();
	TestTrue(TEXT("Unequip Armor"), Fixture.Equipment->TryUnequipItem(Arm.InstanceId));
	Fixture.TestCounts(TEXT("Armor unequipped"), 1, 0);
	Fixture.TestProjections(TEXT("Armor unequipped"), { Main.InstanceId, Sub.InstanceId, Acc.InstanceId }, { MainVisual, SubVisual });
	TestFalse(TEXT("Armor no longer equipped"), Fixture.Equipment->IsEquipped(Arm.InstanceId));
	Fixture.TestSlot(TEXT("Armor empty"), EDGEquipmentSlot::Armor, FDGItemInstanceId());

	TestTrue(TEXT("Unequip MainWeapon"), Fixture.Equipment->TryUnequipItem(Main.InstanceId));
	Fixture.TestCounts(TEXT("Main unequipped"), 2, 1);
	Fixture.TestProjections(TEXT("Main unequipped"), { Sub.InstanceId, Acc.InstanceId }, { SubVisual });

	ExpectWarning(*this, TEXT("TryUnequipItem: InstanceId not equipped"), 2);
	ExpectWarning(*this, TEXT("TryUnequipItem: invalid InstanceId"), 1);

	FEquipmentFixture::FState Before = Fixture.Snapshot();
	TestFalse(TEXT("Unequip already-unequipped Id fails"), Fixture.Equipment->TryUnequipItem(Main.InstanceId));
	TestFalse(TEXT("Unequip unknown Id fails"), Fixture.Equipment->TryUnequipItem(FDGItemInstanceId::NewInstanceId()));
	TestFalse(TEXT("Unequip invalid Id fails"), Fixture.Equipment->TryUnequipItem(FDGItemInstanceId()));
	Fixture.TestUnchanged(TEXT("After failed unequips"), Before);
	Fixture.TestCounts(TEXT("After failed unequips"), 2, 1);

	Fixture.Equipment->ResetEquipment();
	Fixture.TestCounts(TEXT("Reset"), 3, 2);
	Fixture.TestProjections(TEXT("Reset"), {}, {});
	for (EDGEquipmentSlot Slot : { EDGEquipmentSlot::MainWeapon, EDGEquipmentSlot::SubWeapon, EDGEquipmentSlot::Armor, EDGEquipmentSlot::Accessory })
	{
		Fixture.TestSlot(TEXT("Slot empty after Reset"), Slot, FDGItemInstanceId());
	}

	Fixture.Equipment->ResetEquipment();
	Fixture.TestCounts(TEXT("Reset on empty"), 3, 2);

	// Reset만 Armor/Accessory로 이뤄진 경우 외형 Delegate가 호출되지 않는다.
	TestTrue(TEXT("Re-equip Accessory after Reset"), Fixture.Equipment->EquipFromLoadout(Acc.InstanceId));
	Fixture.Equipment->ResetEquipment();
	Fixture.TestCounts(TEXT("Accessory-only Reset"), 5, 2);

	// EquipmentComponent는 SessionInventory를 변경하지 않는다.
	TestEqual(TEXT("LoadoutItems intact"), Fixture.Session->GetLoadoutItems().Num(), 4);
	return true;
}

// ---------------------------------------------------------------------------------------------
// 권한 없는 Mutation 거부(Role 기반 HasAuthority 분기). 실제 원격 클라이언트는 Dungeon.Equipment.Network에서 검증한다.
// ---------------------------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGEquipmentRejectWithoutAuthorityTest, "Dungeon.Equipment.RejectWithoutAuthority", TestFlags)
bool FDGEquipmentRejectWithoutAuthorityTest::RunTest(const FString& Parameters)
{
	FEquipmentFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	TStrongObjectPtr<UDGWeaponData> Weapon = MakeWeapon();
	const FDGSessionLoadoutEntry Main = FEquipmentFixture::MakeEntry(Weapon.Get(), EDGEquipmentSlot::MainWeapon);
	const FDGSessionLoadoutEntry Sub = FEquipmentFixture::MakeEntry(Weapon.Get(), EDGEquipmentSlot::SubWeapon);
	Fixture.Session->InitializeSessionInventory({ Main, Sub });
	TestTrue(TEXT("Fixture equip Main"), Fixture.Equipment->EquipFromLoadout(Main.InstanceId));

	const FEquipmentFixture::FState Before = Fixture.Snapshot();
	Fixture.ResetCounts();

	ExpectWarning(*this, TEXT("EquipFromLoadout: called without authority"), 1);
	ExpectWarning(*this, TEXT("TryUnequipItem: called without authority"), 1);
	ExpectWarning(*this, TEXT("ResetEquipment: called without authority"), 1);

	AActor* Owner = Fixture.GetOwner();
	Owner->SetRole(ROLE_SimulatedProxy);
	TestFalse(TEXT("Owner has no authority"), Owner->HasAuthority());

	TestFalse(TEXT("EquipFromLoadout rejected"), Fixture.Equipment->EquipFromLoadout(Sub.InstanceId));
	TestFalse(TEXT("TryUnequipItem rejected"), Fixture.Equipment->TryUnequipItem(Main.InstanceId));
	Fixture.Equipment->ResetEquipment();
	FDGItemInstanceId Found;
	TestFalse(TEXT("FindEquippedInstanceId is server-only"), Fixture.Equipment->FindEquippedInstanceId(EDGEquipmentSlot::MainWeapon, Found));
	TestTrue(TEXT("IsEquipped still answers from projection"), Fixture.Equipment->IsEquipped(Main.InstanceId));

	Owner->SetRole(ROLE_Authority);

	Fixture.TestUnchanged(TEXT("After unauthorized calls"), Before);
	Fixture.TestSlot(TEXT("MainWeapon kept"), EDGEquipmentSlot::MainWeapon, Main.InstanceId);
	Fixture.TestSlot(TEXT("SubWeapon empty"), EDGEquipmentSlot::SubWeapon, FDGItemInstanceId());
	Fixture.TestCounts(TEXT("After unauthorized calls"), 0, 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
