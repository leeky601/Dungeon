// A2: Dungeon Entry Lock/Unlock(H3, H4, H8), All-or-nothing, 단일 프로세스 서버 권한 분기, HubStorage Add/Remove/Stack 회귀 테스트.
// Production API만 호출한다. 권한 테스트는 Owner Actor의 Role을 바꿔 HasAuthority() 분기만 검증하며,
// 실제 네트워크 클라이언트 요청 거부/OwnerOnly 복제는 A4(CQTest) 범위다.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "DGInventoryTestFixture.h"

using namespace DGInventoryTests;

namespace DGInventoryTests
{
	void TestLock(FAutomationTestBase& Test, const FHubFixture& Fixture, const TCHAR* What, FDGItemInstanceId InstanceId,
		EDGItemLockState ExpectedState, const FGuid& ExpectedSessionId)
	{
		FDGOwnedItemEntry Entry;
		if (Test.TestTrue(FString::Printf(TEXT("%s: entry exists"), What), Fixture.Hub->FindEntryByInstanceId(InstanceId, Entry)))
		{
			Test.TestEqual(FString::Printf(TEXT("%s: LockState"), What), Entry.LockState, ExpectedState);
			Test.TestEqual(FString::Printf(TEXT("%s: LockingSessionId"), What), Entry.LockingSessionId, ExpectedSessionId);
		}
	}

	bool OutLoadoutHas(const TArray<FDGSessionLoadoutEntry>& OutLoadout, FDGItemInstanceId InstanceId, EDGEquipmentSlot Slot)
	{
		return OutLoadout.ContainsByPredicate([&](const FDGSessionLoadoutEntry& Entry)
		{
			return Entry.InstanceId == InstanceId && Entry.EntryLoadoutSlot == Slot;
		});
	}
}

// ---------------------------------------------------------------------------------------------
// H3: 4슬롯 Loadout 전체 Lock → 같은 SessionId로 Release
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubEntryLockFullLoadoutTest, "Dungeon.Inventory.HubEntry.LockAndReleaseFullLoadout", TestFlags)
bool FDGHubEntryLockFullLoadoutTest::RunTest(const FString& Parameters)
{
	FHubFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const TStrongObjectPtr<UDGWeaponData> WeaponData = MakeWeapon();
	const TStrongObjectPtr<UDGEquipmentData> ArmorData = MakeArmor();
	const TStrongObjectPtr<UDGEquipmentData> AccessoryData = MakeAccessory();
	const FDGItemInstanceId W1 = Fixture.AddInstanced(WeaponData.Get());
	const FDGItemInstanceId W2 = Fixture.AddInstanced(WeaponData.Get());
	const FDGItemInstanceId AR = Fixture.AddInstanced(ArmorData.Get());
	const FDGItemInstanceId AC = Fixture.AddInstanced(AccessoryData.Get());
	TestTrue(TEXT("Setup Set(W1, MainWeapon)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::MainWeapon));
	TestTrue(TEXT("Setup Set(W2, SubWeapon)"), Fixture.Hub->SetLoadoutEquipment(W2, EDGEquipmentSlot::SubWeapon));
	TestTrue(TEXT("Setup Set(AR, Armor)"), Fixture.Hub->SetLoadoutEquipment(AR, EDGEquipmentSlot::Armor));
	TestTrue(TEXT("Setup Set(AC, Accessory)"), Fixture.Hub->SetLoadoutEquipment(AC, EDGEquipmentSlot::Accessory));
	Fixture.ResetBroadcastCount();

	const FGuid S1 = FGuid::NewGuid();
	TArray<FDGSessionLoadoutEntry> OutLoadout;
	TestTrue(TEXT("TryBeginDungeonEntry(S1)"), Fixture.Hub->TryBeginDungeonEntry(S1, OutLoadout));

	TestEqual(TEXT("OutLoadout count"), OutLoadout.Num(), 4);
	TestTrue(TEXT("OutLoadout W1/MainWeapon"), OutLoadoutHas(OutLoadout, W1, EDGEquipmentSlot::MainWeapon));
	TestTrue(TEXT("OutLoadout W2/SubWeapon"), OutLoadoutHas(OutLoadout, W2, EDGEquipmentSlot::SubWeapon));
	TestTrue(TEXT("OutLoadout AR/Armor"), OutLoadoutHas(OutLoadout, AR, EDGEquipmentSlot::Armor));
	TestTrue(TEXT("OutLoadout AC/Accessory"), OutLoadoutHas(OutLoadout, AC, EDGEquipmentSlot::Accessory));
	for (const FDGItemInstanceId& Id : { W1, W2, AR, AC })
	{
		TestLock(*this, Fixture, TEXT("After Begin"), Id, EDGItemLockState::Locked, S1);
	}
	TestEqual(TEXT("Begin broadcast count"), Fixture.GetBroadcastCount(), 1);

	Fixture.ResetBroadcastCount();
	TestTrue(TEXT("ReleaseDungeonEntryLocks(S1)"), Fixture.Hub->ReleaseDungeonEntryLocks(S1));

	for (const FDGItemInstanceId& Id : { W1, W2, AR, AC })
	{
		TestLock(*this, Fixture, TEXT("After Release"), Id, EDGItemLockState::Available, FGuid());
	}
	// Release는 Lock만 되돌리고 Loadout 선택은 유지한다.
	Fixture.TestSlot(TEXT("W1 after Release"), W1, EDGEquipmentSlot::MainWeapon);
	Fixture.TestSlot(TEXT("W2 after Release"), W2, EDGEquipmentSlot::SubWeapon);
	Fixture.TestSlot(TEXT("AR after Release"), AR, EDGEquipmentSlot::Armor);
	Fixture.TestSlot(TEXT("AC after Release"), AC, EDGEquipmentSlot::Accessory);
	TestEqual(TEXT("Release broadcast count"), Fixture.GetBroadcastCount(), 1);

	return true;
}

// ---------------------------------------------------------------------------------------------
// H4: 입장 자격 — 무기(MainWeapon/SubWeapon) 최소 1개. 빈 Loadout, Armor/Accessory 전용 Loadout은 거부하고
//     MainWeapon 단독, SubWeapon 단독 Loadout은 허용한다. 실패 시 OwnedItems/Lock/OutLoadout/Broadcast 불변.
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubEntryWeaponRequirementTest, "Dungeon.Inventory.HubEntry.WeaponRequirement", TestFlags)
bool FDGHubEntryWeaponRequirementTest::RunTest(const FString& Parameters)
{
	FHubFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const TStrongObjectPtr<UDGWeaponData> WeaponData = MakeWeapon();
	const TStrongObjectPtr<UDGEquipmentData> ArmorData = MakeArmor();
	const TStrongObjectPtr<UDGEquipmentData> AccessoryData = MakeAccessory();
	const FDGItemInstanceId W1 = Fixture.AddInstanced(WeaponData.Get());
	const FDGItemInstanceId W2 = Fixture.AddInstanced(WeaponData.Get());
	const FDGItemInstanceId AR = Fixture.AddInstanced(ArmorData.Get());
	const FDGItemInstanceId AC = Fixture.AddInstanced(AccessoryData.Get());

	// 실패 시 호출자 배열이 그대로인지 sentinel로 확인한다.
	FDGSessionLoadoutEntry Sentinel;
	Sentinel.InstanceId = FDGItemInstanceId::NewInstanceId();

	auto ExpectRejected = [&](const TCHAR* What)
	{
		const TArray<FDGOwnedItemEntry> Before = Fixture.Snapshot();
		Fixture.ResetBroadcastCount();
		TArray<FDGSessionLoadoutEntry> OutLoadout = { Sentinel };

		TestFalse(FString::Printf(TEXT("%s: TryBeginDungeonEntry"), What), Fixture.Hub->TryBeginDungeonEntry(FGuid::NewGuid(), OutLoadout));
		Fixture.TestUnchanged(What, Before);
		for (const FDGItemInstanceId& Id : { W1, W2, AR, AC })
		{
			TestLock(*this, Fixture, What, Id, EDGItemLockState::Available, FGuid());
		}
		TestTrue(FString::Printf(TEXT("%s: OutLoadout untouched"), What), OutLoadout.Num() == 1 && OutLoadout[0].InstanceId == Sentinel.InstanceId);
		TestEqual(FString::Printf(TEXT("%s: broadcast count"), What), Fixture.GetBroadcastCount(), 0);
	};

	ExpectWarning(*this, TEXT("TryBeginDungeonEntry: loadout has no weapon"), 2);

	// (a) 선택된 장비 없음: 거부.
	ExpectRejected(TEXT("(a) Empty loadout"));

	// (b) Armor/Accessory만 선택: 거부. 두 슬롯의 선택 자체는 유지된다.
	TestTrue(TEXT("(b) Setup Set(AR, Armor)"), Fixture.Hub->SetLoadoutEquipment(AR, EDGEquipmentSlot::Armor));
	TestTrue(TEXT("(b) Setup Set(AC, Accessory)"), Fixture.Hub->SetLoadoutEquipment(AC, EDGEquipmentSlot::Accessory));
	ExpectRejected(TEXT("(b) Armor/Accessory only"));
	Fixture.TestSlot(TEXT("(b) AR selection kept"), AR, EDGEquipmentSlot::Armor);
	Fixture.TestSlot(TEXT("(b) AC selection kept"), AC, EDGEquipmentSlot::Accessory);
	TestTrue(TEXT("(b) Cleanup Clear(AR)"), Fixture.Hub->ClearLoadoutEquipment(AR));
	TestTrue(TEXT("(b) Cleanup Clear(AC)"), Fixture.Hub->ClearLoadoutEquipment(AC));

	// (c) MainWeapon만 선택: 성공, OutLoadout 1개, 선택된 W1만 Lock.
	TestTrue(TEXT("(c) Setup Set(W1, MainWeapon)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::MainWeapon));
	Fixture.ResetBroadcastCount();

	const FGuid S2 = FGuid::NewGuid();
	TArray<FDGSessionLoadoutEntry> OutMain;
	TestTrue(TEXT("(c) TryBeginDungeonEntry(S2)"), Fixture.Hub->TryBeginDungeonEntry(S2, OutMain));
	TestEqual(TEXT("(c) OutLoadout count"), OutMain.Num(), 1);
	TestTrue(TEXT("(c) OutLoadout W1/MainWeapon"), OutLoadoutHas(OutMain, W1, EDGEquipmentSlot::MainWeapon));
	TestLock(*this, Fixture, TEXT("(c) W1"), W1, EDGItemLockState::Locked, S2);
	TestLock(*this, Fixture, TEXT("(c) W2"), W2, EDGItemLockState::Available, FGuid());
	TestEqual(TEXT("(c) Begin broadcast count"), Fixture.GetBroadcastCount(), 1);

	TestTrue(TEXT("(c) ReleaseDungeonEntryLocks(S2)"), Fixture.Hub->ReleaseDungeonEntryLocks(S2));
	TestLock(*this, Fixture, TEXT("(c) W1 after Release"), W1, EDGItemLockState::Available, FGuid());
	// Hub Loadout 편집 중 무기 0개 상태는 허용된다.
	TestTrue(TEXT("(c) Cleanup Clear(W1)"), Fixture.Hub->ClearLoadoutEquipment(W1));

	// (d) SubWeapon만 선택: 성공, OutLoadout 1개, 선택된 W2만 Lock.
	TestTrue(TEXT("(d) Setup Set(W2, SubWeapon)"), Fixture.Hub->SetLoadoutEquipment(W2, EDGEquipmentSlot::SubWeapon));
	Fixture.ResetBroadcastCount();

	const FGuid S3 = FGuid::NewGuid();
	TArray<FDGSessionLoadoutEntry> OutSub;
	TestTrue(TEXT("(d) TryBeginDungeonEntry(S3)"), Fixture.Hub->TryBeginDungeonEntry(S3, OutSub));
	TestEqual(TEXT("(d) OutLoadout count"), OutSub.Num(), 1);
	TestTrue(TEXT("(d) OutLoadout W2/SubWeapon"), OutLoadoutHas(OutSub, W2, EDGEquipmentSlot::SubWeapon));
	TestLock(*this, Fixture, TEXT("(d) W1"), W1, EDGItemLockState::Available, FGuid());
	TestLock(*this, Fixture, TEXT("(d) W2"), W2, EDGItemLockState::Locked, S3);
	TestEqual(TEXT("(d) Begin broadcast count"), Fixture.GetBroadcastCount(), 1);

	TestTrue(TEXT("(d) ReleaseDungeonEntryLocks(S3)"), Fixture.Hub->ReleaseDungeonEntryLocks(S3));
	TestLock(*this, Fixture, TEXT("(d) W2 after Release"), W2, EDGItemLockState::Available, FGuid());
	TestEqual(TEXT("(d) total broadcast count"), Fixture.GetBroadcastCount(), 2);

	return true;
}

// ---------------------------------------------------------------------------------------------
// H8: Locked 장비는 Hub에서 변경/해제/제거/재반입 불가, 다른 SessionId Release는 영향 없음
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubEntryLockedRejectsTest, "Dungeon.Inventory.HubEntry.LockedEntryRejectsChanges", TestFlags)
bool FDGHubEntryLockedRejectsTest::RunTest(const FString& Parameters)
{
	FHubFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const TStrongObjectPtr<UDGWeaponData> WeaponData = MakeWeapon();
	const FDGItemInstanceId W1 = Fixture.AddInstanced(WeaponData.Get());
	const FDGItemInstanceId W2 = Fixture.AddInstanced(WeaponData.Get());
	TestTrue(TEXT("Setup Set(W1, MainWeapon)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::MainWeapon));

	const FGuid S4 = FGuid::NewGuid();
	TArray<FDGSessionLoadoutEntry> OutLoadout;
	TestTrue(TEXT("Setup TryBeginDungeonEntry(S4)"), Fixture.Hub->TryBeginDungeonEntry(S4, OutLoadout));
	const TArray<FDGOwnedItemEntry> Before = Fixture.Snapshot();
	Fixture.ResetBroadcastCount();

	ExpectWarning(*this, TEXT("SetLoadoutEquipment: entry is locked"));
	ExpectWarning(*this, TEXT("SetLoadoutEquipment: existing slot occupant is locked"));
	ExpectWarning(*this, TEXT("ClearLoadoutEquipment: entry is locked"));
	ExpectWarning(*this, TEXT("RemoveOwnedItem: entry is locked by session"));
	ExpectWarning(*this, TEXT("TryBeginDungeonEntry: entry already locked by session"));

	TestFalse(TEXT("(a) Set(W1, SubWeapon)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::SubWeapon));
	TestFalse(TEXT("(b) Set(W2, MainWeapon)"), Fixture.Hub->SetLoadoutEquipment(W2, EDGEquipmentSlot::MainWeapon));
	TestFalse(TEXT("Clear(W1)"), Fixture.Hub->ClearLoadoutEquipment(W1));
	TestFalse(TEXT("RemoveOwnedItem(W1)"), Fixture.Hub->RemoveOwnedItem(W1));
	TArray<FDGSessionLoadoutEntry> OutRepeat;
	TestFalse(TEXT("Repeat TryBeginDungeonEntry(S4)"), Fixture.Hub->TryBeginDungeonEntry(S4, OutRepeat));

	// 다른 SessionId의 Release는 성공하지만 S4 Lock을 건드리지 않는다.
	TestTrue(TEXT("ReleaseDungeonEntryLocks(other session)"), Fixture.Hub->ReleaseDungeonEntryLocks(FGuid::NewGuid()));

	Fixture.TestUnchanged(TEXT("After rejected requests"), Before);
	Fixture.TestSlot(TEXT("W1 stays MainWeapon"), W1, EDGEquipmentSlot::MainWeapon);
	TestLock(*this, Fixture, TEXT("W1 stays locked"), W1, EDGItemLockState::Locked, S4);
	TestEqual(TEXT("Broadcast count while locked"), Fixture.GetBroadcastCount(), 0);

	// Release 후에는 같은 요청(b)이 성공한다 — 거부 원인이 Lock이었음을 확인.
	TestTrue(TEXT("ReleaseDungeonEntryLocks(S4)"), Fixture.Hub->ReleaseDungeonEntryLocks(S4));
	TestTrue(TEXT("Set(W2, MainWeapon) after Release"), Fixture.Hub->SetLoadoutEquipment(W2, EDGEquipmentSlot::MainWeapon));
	Fixture.TestSlot(TEXT("W1 after replace"), W1, EDGEquipmentSlot::None);
	Fixture.TestSlot(TEXT("W2 after replace"), W2, EDGEquipmentSlot::MainWeapon);
	TestEqual(TEXT("Broadcast count after Release + Set"), Fixture.GetBroadcastCount(), 2);

	return true;
}

// ---------------------------------------------------------------------------------------------
// All-or-nothing: 대상 중 하나라도 실패하면 아무 Entry도 Lock되지 않고 OutLoadout도 바뀌지 않는다.
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubEntryAllOrNothingTest, "Dungeon.Inventory.HubEntry.AllOrNothingOnLockedTarget", TestFlags)
bool FDGHubEntryAllOrNothingTest::RunTest(const FString& Parameters)
{
	FHubFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	// 추가 순서 W1, AR, AC, W0 — 첫 실패 대상(AR)의 앞뒤에 정상 대상이 있도록 배치한다.
	// W0는 입장 자격(무기 최소 1개)을 충족시켜 AR을 SX로 Lock하기 위한 Setup 전용 무기이며, 가장 뒤에 둔다.
	const TStrongObjectPtr<UDGWeaponData> WeaponData = MakeWeapon();
	const TStrongObjectPtr<UDGEquipmentData> ArmorData = MakeArmor();
	const TStrongObjectPtr<UDGEquipmentData> AccessoryData = MakeAccessory();
	const FDGItemInstanceId W1 = Fixture.AddInstanced(WeaponData.Get());
	const FDGItemInstanceId AR = Fixture.AddInstanced(ArmorData.Get());
	const FDGItemInstanceId AC = Fixture.AddInstanced(AccessoryData.Get());
	const FDGItemInstanceId W0 = Fixture.AddInstanced(WeaponData.Get());

	// W0(SubWeapon)/AR을 선택해 다른 세션(SX)으로 먼저 Lock한 뒤, W1/AC를 추가 선택한다(Production API 경로만 사용).
	TestTrue(TEXT("Setup Set(W0, SubWeapon)"), Fixture.Hub->SetLoadoutEquipment(W0, EDGEquipmentSlot::SubWeapon));
	TestTrue(TEXT("Setup Set(AR, Armor)"), Fixture.Hub->SetLoadoutEquipment(AR, EDGEquipmentSlot::Armor));
	const FGuid SX = FGuid::NewGuid();
	TArray<FDGSessionLoadoutEntry> OutSetup;
	TestTrue(TEXT("Setup TryBeginDungeonEntry(SX)"), Fixture.Hub->TryBeginDungeonEntry(SX, OutSetup));
	TestTrue(TEXT("Setup Set(W1, MainWeapon)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::MainWeapon));
	TestTrue(TEXT("Setup Set(AC, Accessory)"), Fixture.Hub->SetLoadoutEquipment(AC, EDGEquipmentSlot::Accessory));
	const TArray<FDGOwnedItemEntry> Before = Fixture.Snapshot();
	Fixture.ResetBroadcastCount();

	// OutLoadout은 성공 시에만 채워진다 — 실패 시 호출자 배열이 그대로인지 sentinel로 확인한다.
	FDGSessionLoadoutEntry Sentinel;
	Sentinel.InstanceId = FDGItemInstanceId::NewInstanceId();
	TArray<FDGSessionLoadoutEntry> OutLoadout = { Sentinel };

	ExpectWarning(*this, TEXT("TryBeginDungeonEntry: entry already locked by session"));
	TestFalse(TEXT("TryBeginDungeonEntry(S5)"), Fixture.Hub->TryBeginDungeonEntry(FGuid::NewGuid(), OutLoadout));

	Fixture.TestUnchanged(TEXT("After failed Begin"), Before);
	TestLock(*this, Fixture, TEXT("W1 not locked"), W1, EDGItemLockState::Available, FGuid());
	TestLock(*this, Fixture, TEXT("AC not locked"), AC, EDGItemLockState::Available, FGuid());
	TestLock(*this, Fixture, TEXT("AR keeps SX lock"), AR, EDGItemLockState::Locked, SX);
	TestLock(*this, Fixture, TEXT("W0 keeps SX lock"), W0, EDGItemLockState::Locked, SX);
	TestTrue(TEXT("OutLoadout untouched"), OutLoadout.Num() == 1 && OutLoadout[0].InstanceId == Sentinel.InstanceId);
	TestEqual(TEXT("Broadcast count"), Fixture.GetBroadcastCount(), 0);

	return true;
}

// BuildSessionLoadout 단계 실패(비정상 저장 데이터)와 무효 SessionId도 아무 상태를 바꾸지 않는다.
// 중복 Slot/비호환 Slot 상태는 SetLoadoutEquipment로 만들 수 없으므로, Persistence에서 비정상 데이터가 로드된 상황을
// AddOwnedItem(LoadoutSlot 지정 Entry)으로 재현한다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubEntryRejectInvalidSnapshotTest, "Dungeon.Inventory.HubEntry.RejectInvalidSnapshotAndSessionId", TestFlags)
bool FDGHubEntryRejectInvalidSnapshotTest::RunTest(const FString& Parameters)
{
	ExpectWarning(*this, TEXT("BuildSessionLoadout: rejected duplicate LoadoutSlot"));
	ExpectWarning(*this, TEXT("BuildSessionLoadout: rejected entry whose LoadoutSlot isn't compatible"));
	ExpectWarning(*this, TEXT("TryBeginDungeonEntry: BuildSessionLoadout failed"), 2);
	ExpectWarning(*this, TEXT("TryBeginDungeonEntry: invalid SessionId"));
	ExpectWarning(*this, TEXT("ReleaseDungeonEntryLocks: invalid SessionId"));

	auto AddSelected = [](FHubFixture& Fixture, UDGEquipmentData* Data, EDGEquipmentSlot Slot)
	{
		FDGOwnedItemEntry Entry;
		Entry.InstanceId = FDGItemInstanceId::NewInstanceId();
		Entry.ItemData = Data;
		Entry.Count = 1;
		Entry.LoadoutSlot = Slot;
		return Fixture.Hub->AddOwnedItem(Entry);
	};

	auto ExpectBeginRejected = [this](FHubFixture& Fixture, const TCHAR* What)
	{
		const TArray<FDGOwnedItemEntry> Before = Fixture.Snapshot();
		Fixture.ResetBroadcastCount();

		TArray<FDGSessionLoadoutEntry> OutLoadout;
		TestFalse(FString::Printf(TEXT("%s: TryBeginDungeonEntry"), What), Fixture.Hub->TryBeginDungeonEntry(FGuid::NewGuid(), OutLoadout));
		TestEqual(FString::Printf(TEXT("%s: OutLoadout count"), What), OutLoadout.Num(), 0);
		Fixture.TestUnchanged(What, Before);
		TestEqual(FString::Printf(TEXT("%s: broadcast count"), What), Fixture.GetBroadcastCount(), 0);
	};

	const TStrongObjectPtr<UDGWeaponData> WeaponData = MakeWeapon();
	const TStrongObjectPtr<UDGEquipmentData> ArmorData = MakeArmor();

	{
		FHubFixture Fixture(*this);
		if (!Fixture.Initialize())
		{
			return false;
		}
		TestTrue(TEXT("Setup duplicate slot #1"), AddSelected(Fixture, WeaponData.Get(), EDGEquipmentSlot::MainWeapon));
		TestTrue(TEXT("Setup duplicate slot #2"), AddSelected(Fixture, WeaponData.Get(), EDGEquipmentSlot::MainWeapon));
		ExpectBeginRejected(Fixture, TEXT("Duplicate LoadoutSlot"));
	}

	{
		FHubFixture Fixture(*this);
		if (!Fixture.Initialize())
		{
			return false;
		}
		TestTrue(TEXT("Setup incompatible slot"), AddSelected(Fixture, ArmorData.Get(), EDGEquipmentSlot::MainWeapon));
		ExpectBeginRejected(Fixture, TEXT("Incompatible LoadoutSlot"));
	}

	{
		FHubFixture Fixture(*this);
		if (!Fixture.Initialize())
		{
			return false;
		}
		TestTrue(TEXT("Setup valid selection"), AddSelected(Fixture, WeaponData.Get(), EDGEquipmentSlot::MainWeapon));
		const TArray<FDGOwnedItemEntry> Before = Fixture.Snapshot();
		Fixture.ResetBroadcastCount();

		TArray<FDGSessionLoadoutEntry> OutLoadout;
		TestFalse(TEXT("TryBeginDungeonEntry(invalid SessionId)"), Fixture.Hub->TryBeginDungeonEntry(FGuid(), OutLoadout));
		TestFalse(TEXT("ReleaseDungeonEntryLocks(invalid SessionId)"), Fixture.Hub->ReleaseDungeonEntryLocks(FGuid()));
		Fixture.TestUnchanged(TEXT("Invalid SessionId"), Before);
		TestEqual(TEXT("Invalid SessionId: broadcast count"), Fixture.GetBroadcastCount(), 0);
	}

	return true;
}

// ---------------------------------------------------------------------------------------------
// 단일 프로세스 서버 권한 분기: HasAuthority()==false면 모든 Mutation/Debug 진입점이 거부된다.
// (실제 원격 클라이언트에서의 호출 거부는 A4에서 별도로 검증한다.)
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubStorageAuthorityTest, "Dungeon.Inventory.HubStorage.RejectWithoutAuthority", TestFlags)
bool FDGHubStorageAuthorityTest::RunTest(const FString& Parameters)
{
	FHubFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const TStrongObjectPtr<UDGWeaponData> WeaponData = MakeWeapon();
	const TStrongObjectPtr<UDGItemData> StackData = MakeStackData(10);
	const FDGItemInstanceId W1 = Fixture.AddInstanced(WeaponData.Get());
	const FDGItemInstanceId W2 = Fixture.AddInstanced(WeaponData.Get());
	TestTrue(TEXT("Setup stack"), Fixture.AddStack(StackData.Get(), 3));
	TestTrue(TEXT("Setup Set(W1, MainWeapon)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::MainWeapon));
	const TArray<FDGOwnedItemEntry> Before = Fixture.Snapshot();
	Fixture.ResetBroadcastCount();

	AActor* Owner = Fixture.GetOwner();
	Owner->SetRole(ROLE_SimulatedProxy);
	if (!TestFalse(TEXT("Owner has no authority"), Owner->HasAuthority()))
	{
		Owner->SetRole(ROLE_Authority);
		return false;
	}

	ExpectWarning(*this, TEXT("] AddOwnedItem: called without authority"));
	ExpectWarning(*this, TEXT("] RemoveOwnedItem: called without authority"));
	ExpectWarning(*this, TEXT("] RemoveStackItem: called without authority"));
	ExpectWarning(*this, TEXT("] SetLoadoutEquipment: called without authority"));
	ExpectWarning(*this, TEXT("] ClearLoadoutEquipment: called without authority"));
	ExpectWarning(*this, TEXT("] TryBeginDungeonEntry: called without authority"));
	ExpectWarning(*this, TEXT("] ReleaseDungeonEntryLocks: called without authority"));
	ExpectWarning(*this, TEXT("] Debug_AddTestOwnedItem: called without authority"));
	ExpectWarning(*this, TEXT("] Debug_AddTestInstancedItem: called without authority"));

	FDGOwnedItemEntry NewEntry;
	NewEntry.InstanceId = FDGItemInstanceId::NewInstanceId();
	NewEntry.ItemData = WeaponData.Get();
	NewEntry.Count = 1;
	TestFalse(TEXT("AddOwnedItem"), Fixture.Hub->AddOwnedItem(NewEntry));
	TestFalse(TEXT("RemoveOwnedItem"), Fixture.Hub->RemoveOwnedItem(W2));
	TestFalse(TEXT("RemoveStackItem"), Fixture.Hub->RemoveStackItem(StackData.Get(), 1));
	TestFalse(TEXT("SetLoadoutEquipment"), Fixture.Hub->SetLoadoutEquipment(W2, EDGEquipmentSlot::SubWeapon));
	TestFalse(TEXT("ClearLoadoutEquipment"), Fixture.Hub->ClearLoadoutEquipment(W1));
	TArray<FDGSessionLoadoutEntry> OutLoadout;
	TestFalse(TEXT("TryBeginDungeonEntry"), Fixture.Hub->TryBeginDungeonEntry(FGuid::NewGuid(), OutLoadout));
	TestFalse(TEXT("ReleaseDungeonEntryLocks"), Fixture.Hub->ReleaseDungeonEntryLocks(FGuid::NewGuid()));
	Fixture.Hub->Debug_AddTestOwnedItem(StackData.Get(), 1);
	TestFalse(TEXT("Debug_AddTestInstancedItem returns invalid Id"), Fixture.Hub->Debug_AddTestInstancedItem(WeaponData.Get()).HasInstanceId());

	Owner->SetRole(ROLE_Authority);

	Fixture.TestUnchanged(TEXT("Without authority"), Before);
	TestEqual(TEXT("Broadcast count"), Fixture.GetBroadcastCount(), 0);

	return true;
}

// ---------------------------------------------------------------------------------------------
// HubStorage Add 회귀: 구조적 유효성, ItemType 개체화 규칙, 중복 InstanceId, Stack 병합/MaxStackCount/overflow
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubStorageAddTest, "Dungeon.Inventory.HubStorage.AddOwnedItemRules", TestFlags)
bool FDGHubStorageAddTest::RunTest(const FString& Parameters)
{
	FHubFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const TStrongObjectPtr<UDGWeaponData> WeaponData = MakeWeapon();
	const TStrongObjectPtr<UDGItemData> StackData = MakeStackData(5);
	const TStrongObjectPtr<UDGItemData> OtherStackData = MakeStackData(5);
	const TStrongObjectPtr<UDGItemData> HugeStackData = MakeStackData(TNumericLimits<int32>::Max());

	// 성공 경로: Instanced 추가, Stack 신규 + 병합(최대치 도달).
	const FDGItemInstanceId W1 = Fixture.AddInstanced(WeaponData.Get());
	TestTrue(TEXT("Add stack 3"), Fixture.AddStack(StackData.Get(), 3));
	TestTrue(TEXT("Merge stack +2 (= Max 5)"), Fixture.AddStack(StackData.Get(), 2));
	TestEqual(TEXT("Stack count after merge"), Fixture.GetStackCount(StackData.Get()), 5);
	TestTrue(TEXT("Add huge stack Max-1"), Fixture.AddStack(HugeStackData.Get(), TNumericLimits<int32>::Max() - 1));
	TestEqual(TEXT("Entry count after success"), Fixture.Hub->GetOwnedItems().Num(), 3);
	TestEqual(TEXT("Broadcast count after success"), Fixture.GetBroadcastCount(), 4);

	const TArray<FDGOwnedItemEntry> Before = Fixture.Snapshot();
	Fixture.ResetBroadcastCount();

	ExpectWarning(*this, TEXT("AddOwnedItem: rejected structurally inconsistent entry"), 2);
	ExpectWarning(*this, TEXT("AddOwnedItem: rejected entry not matching expected instancing rule"), 2);
	ExpectWarning(*this, TEXT("AddOwnedItem: rejected duplicate InstanceId"));
	ExpectWarning(*this, TEXT("AddOwnedItem: rejected stack merge exceeding MaxStackCount"), 2);
	ExpectWarning(*this, TEXT("AddOwnedItem: rejected new stack exceeding MaxStackCount"));

	// 구조적 유효성: Instanced Count != 1, ItemData 미지정.
	FDGOwnedItemEntry InstancedCountTwo;
	InstancedCountTwo.InstanceId = FDGItemInstanceId::NewInstanceId();
	InstancedCountTwo.ItemData = WeaponData.Get();
	InstancedCountTwo.Count = 2;
	TestFalse(TEXT("Instanced Count 2"), Fixture.Hub->AddOwnedItem(InstancedCountTwo));

	FDGOwnedItemEntry NullItemData;
	NullItemData.Count = 1;
	TestFalse(TEXT("Null ItemData"), Fixture.Hub->AddOwnedItem(NullItemData));

	// 개체화 규칙: Weapon인데 InstanceId 없음 / Consumable인데 InstanceId 있음.
	TestFalse(TEXT("Weapon without InstanceId"), Fixture.AddStack(WeaponData.Get(), 1));
	FDGOwnedItemEntry InstancedConsumable;
	InstancedConsumable.InstanceId = FDGItemInstanceId::NewInstanceId();
	InstancedConsumable.ItemData = OtherStackData.Get();
	InstancedConsumable.Count = 1;
	TestFalse(TEXT("Consumable with InstanceId"), Fixture.Hub->AddOwnedItem(InstancedConsumable));

	// 중복 InstanceId.
	FDGOwnedItemEntry Duplicate;
	Duplicate.InstanceId = W1;
	Duplicate.ItemData = WeaponData.Get();
	Duplicate.Count = 1;
	TestFalse(TEXT("Duplicate InstanceId"), Fixture.Hub->AddOwnedItem(Duplicate));

	// Stack 경계: 최대치 초과 병합, int32 overflow가 날 병합, 신규 스택 최대치 초과.
	TestFalse(TEXT("Merge exceeding Max (5 + 1)"), Fixture.AddStack(StackData.Get(), 1));
	TestFalse(TEXT("Merge that would overflow int32"), Fixture.AddStack(HugeStackData.Get(), 2));
	TestFalse(TEXT("New stack exceeding Max (6 > 5)"), Fixture.AddStack(OtherStackData.Get(), 6));

	Fixture.TestUnchanged(TEXT("After rejected adds"), Before);
	TestEqual(TEXT("Huge stack count preserved"), Fixture.GetStackCount(HugeStackData.Get()), TNumericLimits<int32>::Max() - 1);
	TestEqual(TEXT("Broadcast count after rejects"), Fixture.GetBroadcastCount(), 0);

	return true;
}

// ---------------------------------------------------------------------------------------------
// HubStorage Remove 회귀: Instanced 제거, Stack 부분/전량 차감, 실패 시 상태 보존
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubStorageRemoveTest, "Dungeon.Inventory.HubStorage.RemoveItemRules", TestFlags)
bool FDGHubStorageRemoveTest::RunTest(const FString& Parameters)
{
	FHubFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const TStrongObjectPtr<UDGWeaponData> WeaponData = MakeWeapon();
	const TStrongObjectPtr<UDGItemData> StackData = MakeStackData(10);
	const TStrongObjectPtr<UDGItemData> MissingStackData = MakeStackData(10);
	const FDGItemInstanceId W1 = Fixture.AddInstanced(WeaponData.Get());
	const FDGItemInstanceId W2 = Fixture.AddInstanced(WeaponData.Get());
	TestTrue(TEXT("Setup stack 5"), Fixture.AddStack(StackData.Get(), 5));

	// 실패 경로 먼저: 상태 보존 + Broadcast 없음.
	const TArray<FDGOwnedItemEntry> Before = Fixture.Snapshot();
	Fixture.ResetBroadcastCount();

	ExpectWarning(*this, TEXT("RemoveOwnedItem: invalid InstanceId"));
	ExpectWarning(*this, TEXT("RemoveOwnedItem: entry not found"));
	ExpectWarning(*this, TEXT("RemoveStackItem: invalid Count"), 2);
	ExpectWarning(*this, TEXT("RemoveStackItem: requested Count (6) exceeds owned Count (5)"));
	ExpectWarning(*this, TEXT("RemoveStackItem: stack not found"));

	TestFalse(TEXT("RemoveOwnedItem(invalid Id)"), Fixture.Hub->RemoveOwnedItem(FDGItemInstanceId()));
	TestFalse(TEXT("RemoveOwnedItem(unknown Id)"), Fixture.Hub->RemoveOwnedItem(FDGItemInstanceId::NewInstanceId()));
	TestFalse(TEXT("RemoveStackItem(Count 0)"), Fixture.Hub->RemoveStackItem(StackData.Get(), 0));
	TestFalse(TEXT("RemoveStackItem(Count -1)"), Fixture.Hub->RemoveStackItem(StackData.Get(), -1));
	TestFalse(TEXT("RemoveStackItem(6 > 5)"), Fixture.Hub->RemoveStackItem(StackData.Get(), 6));
	TestFalse(TEXT("RemoveStackItem(missing stack)"), Fixture.Hub->RemoveStackItem(MissingStackData.Get(), 1));

	Fixture.TestUnchanged(TEXT("After rejected removes"), Before);
	TestEqual(TEXT("Broadcast count after rejects"), Fixture.GetBroadcastCount(), 0);

	// 성공 경로.
	TestTrue(TEXT("RemoveOwnedItem(W1)"), Fixture.Hub->RemoveOwnedItem(W1));
	FDGOwnedItemEntry Found;
	TestFalse(TEXT("W1 removed"), Fixture.Hub->FindEntryByInstanceId(W1, Found));
	TestTrue(TEXT("W2 kept"), Fixture.Hub->FindEntryByInstanceId(W2, Found));

	TestTrue(TEXT("RemoveStackItem(2)"), Fixture.Hub->RemoveStackItem(StackData.Get(), 2));
	TestEqual(TEXT("Stack count after partial remove"), Fixture.GetStackCount(StackData.Get()), 3);
	TestTrue(TEXT("RemoveStackItem(3) to zero"), Fixture.Hub->RemoveStackItem(StackData.Get(), 3));
	TestEqual(TEXT("Stack entry removed at zero"), Fixture.GetStackCount(StackData.Get()), 0);

	TestEqual(TEXT("Entry count after removes"), Fixture.Hub->GetOwnedItems().Num(), 1);
	TestEqual(TEXT("Broadcast count after removes"), Fixture.GetBroadcastCount(), 3);

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
