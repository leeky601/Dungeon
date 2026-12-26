// A1: EquipmentCategory/Slot 규칙(V1)과 Hub Loadout 선택(H1, H2, H5, H6, H7, H10) 자동화 테스트.
// Production API만 호출하며, 각 테스트는 자체 Test World / Owner Actor / Component / 임시 DataAsset을 만든다.
//
// 실행: UnrealEditor-Cmd.exe <Dungeon.uproject> -ExecCmds="Automation RunTests Dungeon.Inventory;Quit" -unattended -nullrhi ...

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "DGInventoryTestFixture.h"

#if WITH_EDITOR
#include "Misc/DataValidation.h"
#endif

using namespace DGInventoryTests;

// ---------------------------------------------------------------------------------------------
// V1: EquipmentCategory ↔ Slot 호환성 / Category-Class 정합성 / IsDataValid (메모리 생성 DataAsset 기준)
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGEquipmentCanEquipToSlotTest, "Dungeon.Inventory.Equipment.CanEquipToSlot", TestFlags)
bool FDGEquipmentCanEquipToSlotTest::RunTest(const FString& Parameters)
{
	const TStrongObjectPtr<UDGWeaponData> Weapon = MakeWeapon();
	const TStrongObjectPtr<UDGEquipmentData> Armor = MakeArmor();
	const TStrongObjectPtr<UDGEquipmentData> Accessory = MakeAccessory();
	const TStrongObjectPtr<UDGEquipmentData> NoneCategory = MakeEquipmentData<UDGEquipmentData>(EDGEquipmentCategory::None, EDGItemType::Equipment);

	struct FCase { const UDGEquipmentData* Data; const TCHAR* Name; bool Main, Sub, ArmorSlot, AccessorySlot; };
	const FCase Cases[] =
	{
		{ Weapon.Get(),       TEXT("Weapon"),    true,  true,  false, false },
		{ Armor.Get(),        TEXT("Armor"),     false, false, true,  false },
		{ Accessory.Get(),    TEXT("Accessory"), false, false, false, true  },
		{ NoneCategory.Get(), TEXT("None"),      false, false, false, false },
	};

	for (const FCase& Case : Cases)
	{
		TestEqual(FString::Printf(TEXT("%s -> MainWeapon"), Case.Name), Case.Data->CanEquipToSlot(EDGEquipmentSlot::MainWeapon), Case.Main);
		TestEqual(FString::Printf(TEXT("%s -> SubWeapon"), Case.Name), Case.Data->CanEquipToSlot(EDGEquipmentSlot::SubWeapon), Case.Sub);
		TestEqual(FString::Printf(TEXT("%s -> Armor"), Case.Name), Case.Data->CanEquipToSlot(EDGEquipmentSlot::Armor), Case.ArmorSlot);
		TestEqual(FString::Printf(TEXT("%s -> Accessory"), Case.Name), Case.Data->CanEquipToSlot(EDGEquipmentSlot::Accessory), Case.AccessorySlot);
		TestFalse(FString::Printf(TEXT("%s -> None"), Case.Name), Case.Data->CanEquipToSlot(EDGEquipmentSlot::None));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGEquipmentCategoryConsistencyTest, "Dungeon.Inventory.Equipment.CategoryConsistency", TestFlags)
bool FDGEquipmentCategoryConsistencyTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("WeaponData + Weapon"), MakeWeapon()->HasConsistentEquipmentCategory());
	TestTrue(TEXT("EquipmentData + Armor"), MakeArmor()->HasConsistentEquipmentCategory());
	TestTrue(TEXT("EquipmentData + Accessory"), MakeAccessory()->HasConsistentEquipmentCategory());

	TestFalse(TEXT("WeaponData + Armor"), MakeEquipmentData<UDGWeaponData>(EDGEquipmentCategory::Armor, EDGItemType::Weapon)->HasConsistentEquipmentCategory());
	TestFalse(TEXT("EquipmentData + Weapon"), MakeEquipmentData<UDGEquipmentData>(EDGEquipmentCategory::Weapon, EDGItemType::Equipment)->HasConsistentEquipmentCategory());
	TestFalse(TEXT("EquipmentData + None"), MakeEquipmentData<UDGEquipmentData>(EDGEquipmentCategory::None, EDGItemType::Equipment)->HasConsistentEquipmentCategory());
	TestFalse(TEXT("WeaponData + None"), MakeEquipmentData<UDGWeaponData>(EDGEquipmentCategory::None, EDGItemType::Weapon)->HasConsistentEquipmentCategory());

	return true;
}

#if WITH_EDITOR
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGEquipmentIsDataValidTest, "Dungeon.Inventory.Equipment.IsDataValid", TestFlags)
bool FDGEquipmentIsDataValidTest::RunTest(const FString& Parameters)
{
	auto TestValid = [this](const TCHAR* What, const UDGEquipmentData* Data)
	{
		FDataValidationContext Context;
		const EDataValidationResult Result = Data->IsDataValid(Context);
		TestNotEqual(FString::Printf(TEXT("%s: result is not Invalid"), What), Result, EDataValidationResult::Invalid);
		TestEqual(FString::Printf(TEXT("%s: error count"), What), Context.GetNumErrors(), 0u);
	};

	auto TestInvalid = [this](const TCHAR* What, const UDGEquipmentData* Data)
	{
		FDataValidationContext Context;
		const EDataValidationResult Result = Data->IsDataValid(Context);
		TestEqual(FString::Printf(TEXT("%s: result"), What), Result, EDataValidationResult::Invalid);
		TestEqual(FString::Printf(TEXT("%s: error count"), What), Context.GetNumErrors(), 1u);
	};

	TestValid(TEXT("WeaponData + Weapon"), MakeWeapon().Get());
	TestValid(TEXT("EquipmentData + Armor"), MakeArmor().Get());
	TestValid(TEXT("EquipmentData + Accessory"), MakeAccessory().Get());

	// PIE V1의 "Weapon DA → Armor", "Armor DA → None" 임시 변경과 같은 조건 + 반대 방향 불일치.
	TestInvalid(TEXT("WeaponData + Armor"), MakeEquipmentData<UDGWeaponData>(EDGEquipmentCategory::Armor, EDGItemType::Weapon).Get());
	TestInvalid(TEXT("EquipmentData + None"), MakeEquipmentData<UDGEquipmentData>(EDGEquipmentCategory::None, EDGItemType::Equipment).Get());
	TestInvalid(TEXT("EquipmentData + Weapon"), MakeEquipmentData<UDGEquipmentData>(EDGEquipmentCategory::Weapon, EDGItemType::Equipment).Get());

	return true;
}
#endif

// ---------------------------------------------------------------------------------------------
// Hub Loadout 선택: SetLoadoutEquipment (H1, H2, H5, H6, H7, H10)
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubLoadoutWeaponMainAndSubTest, "Dungeon.Inventory.HubLoadout.WeaponMainAndSub", TestFlags)
bool FDGHubLoadoutWeaponMainAndSubTest::RunTest(const FString& Parameters)
{
	FHubFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	// 같은 DataAsset, 서로 다른 InstanceId.
	const TStrongObjectPtr<UDGWeaponData> WeaponData = MakeWeapon();
	const FDGItemInstanceId W1 = Fixture.AddInstanced(WeaponData.Get());
	const FDGItemInstanceId W2 = Fixture.AddInstanced(WeaponData.Get());
	Fixture.ResetBroadcastCount();

	TestTrue(TEXT("Set(W1, MainWeapon)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::MainWeapon));
	TestTrue(TEXT("Set(W2, SubWeapon)"), Fixture.Hub->SetLoadoutEquipment(W2, EDGEquipmentSlot::SubWeapon));

	Fixture.TestSlot(TEXT("W1"), W1, EDGEquipmentSlot::MainWeapon);
	Fixture.TestSlot(TEXT("W2"), W2, EDGEquipmentSlot::SubWeapon);
	Fixture.TestSlotOccupant(TEXT("MainWeapon"), EDGEquipmentSlot::MainWeapon, W1);
	Fixture.TestSlotOccupant(TEXT("SubWeapon"), EDGEquipmentSlot::SubWeapon, W2);
	TestEqual(TEXT("Broadcast count"), Fixture.GetBroadcastCount(), 2);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubLoadoutArmorAndAccessoryTest, "Dungeon.Inventory.HubLoadout.ArmorAndAccessory", TestFlags)
bool FDGHubLoadoutArmorAndAccessoryTest::RunTest(const FString& Parameters)
{
	FHubFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const TStrongObjectPtr<UDGEquipmentData> ArmorData = MakeArmor();
	const TStrongObjectPtr<UDGEquipmentData> AccessoryData = MakeAccessory();
	const FDGItemInstanceId AR = Fixture.AddInstanced(ArmorData.Get());
	const FDGItemInstanceId AC = Fixture.AddInstanced(AccessoryData.Get());
	Fixture.ResetBroadcastCount();

	TestTrue(TEXT("Set(AR, Armor)"), Fixture.Hub->SetLoadoutEquipment(AR, EDGEquipmentSlot::Armor));
	TestTrue(TEXT("Set(AC, Accessory)"), Fixture.Hub->SetLoadoutEquipment(AC, EDGEquipmentSlot::Accessory));

	Fixture.TestSlot(TEXT("AR"), AR, EDGEquipmentSlot::Armor);
	Fixture.TestSlot(TEXT("AC"), AC, EDGEquipmentSlot::Accessory);
	Fixture.TestSlotOccupant(TEXT("Armor"), EDGEquipmentSlot::Armor, AR);
	Fixture.TestSlotOccupant(TEXT("Accessory"), EDGEquipmentSlot::Accessory, AC);
	TestEqual(TEXT("Broadcast count"), Fixture.GetBroadcastCount(), 2);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubLoadoutMoveWeaponTest, "Dungeon.Inventory.HubLoadout.MoveWeaponBetweenSlots", TestFlags)
bool FDGHubLoadoutMoveWeaponTest::RunTest(const FString& Parameters)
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
	TestTrue(TEXT("Setup Set(W2, SubWeapon)"), Fixture.Hub->SetLoadoutEquipment(W2, EDGEquipmentSlot::SubWeapon));
	Fixture.ResetBroadcastCount();

	// W1을 W2가 점유한 SubWeapon으로 이동 — W2는 선택 해제, MainWeapon은 비게 된다(Swap 아님).
	TestTrue(TEXT("Set(W1, SubWeapon)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::SubWeapon));

	Fixture.TestSlot(TEXT("W1"), W1, EDGEquipmentSlot::SubWeapon);
	Fixture.TestSlot(TEXT("W2"), W2, EDGEquipmentSlot::None);
	Fixture.TestSlotEmpty(TEXT("MainWeapon"), EDGEquipmentSlot::MainWeapon);
	Fixture.TestSlotOccupant(TEXT("SubWeapon"), EDGEquipmentSlot::SubWeapon, W1);
	TestEqual(TEXT("Entry count"), Fixture.Hub->GetOwnedItems().Num(), 2);
	TestEqual(TEXT("Broadcast count"), Fixture.GetBroadcastCount(), 1);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubLoadoutRepeatSetNoOpTest, "Dungeon.Inventory.HubLoadout.RepeatSetIsNoOp", TestFlags)
bool FDGHubLoadoutRepeatSetNoOpTest::RunTest(const FString& Parameters)
{
	FHubFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const TStrongObjectPtr<UDGWeaponData> WeaponData = MakeWeapon();
	const FDGItemInstanceId W1 = Fixture.AddInstanced(WeaponData.Get());
	TestTrue(TEXT("Setup Set(W1, SubWeapon)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::SubWeapon));
	const TArray<FDGOwnedItemEntry> Before = Fixture.Snapshot();
	Fixture.ResetBroadcastCount();

	TestTrue(TEXT("Repeat Set(W1, SubWeapon) returns true"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::SubWeapon));

	Fixture.TestUnchanged(TEXT("No-op"), Before);
	TestEqual(TEXT("Broadcast count"), Fixture.GetBroadcastCount(), 0);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubLoadoutRejectIncompatibleTest, "Dungeon.Inventory.HubLoadout.RejectIncompatibleSlot", TestFlags)
bool FDGHubLoadoutRejectIncompatibleTest::RunTest(const FString& Parameters)
{
	FHubFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const TStrongObjectPtr<UDGWeaponData> WeaponData = MakeWeapon();
	const TStrongObjectPtr<UDGEquipmentData> ArmorData = MakeArmor();
	const FDGItemInstanceId W1 = Fixture.AddInstanced(WeaponData.Get());
	const FDGItemInstanceId AR = Fixture.AddInstanced(ArmorData.Get());
	TestTrue(TEXT("Setup Set(W1, MainWeapon)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::MainWeapon));
	TestTrue(TEXT("Setup Set(AR, Armor)"), Fixture.Hub->SetLoadoutEquipment(AR, EDGEquipmentSlot::Armor));
	const TArray<FDGOwnedItemEntry> Before = Fixture.Snapshot();
	Fixture.ResetBroadcastCount();

	ExpectWarning(*this, TEXT("SetLoadoutEquipment: EquipmentCategory EDGEquipmentCategory::Weapon is not compatible with TargetSlot EDGEquipmentSlot::Armor"));
	ExpectWarning(*this, TEXT("SetLoadoutEquipment: EquipmentCategory EDGEquipmentCategory::Weapon is not compatible with TargetSlot EDGEquipmentSlot::Accessory"));
	ExpectWarning(*this, TEXT("SetLoadoutEquipment: EquipmentCategory EDGEquipmentCategory::Armor is not compatible with TargetSlot EDGEquipmentSlot::MainWeapon"));
	ExpectWarning(*this, TEXT("SetLoadoutEquipment: TargetSlot is None"));

	TestFalse(TEXT("Set(W1, Armor)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::Armor));
	TestFalse(TEXT("Set(W1, Accessory)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::Accessory));
	TestFalse(TEXT("Set(AR, MainWeapon)"), Fixture.Hub->SetLoadoutEquipment(AR, EDGEquipmentSlot::MainWeapon));
	TestFalse(TEXT("Set(W1, None)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::None));

	Fixture.TestUnchanged(TEXT("After rejected requests"), Before);
	TestEqual(TEXT("Broadcast count"), Fixture.GetBroadcastCount(), 0);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDGHubLoadoutRejectInvalidIdTest, "Dungeon.Inventory.HubLoadout.RejectInvalidInstanceId", TestFlags)
bool FDGHubLoadoutRejectInvalidIdTest::RunTest(const FString& Parameters)
{
	FHubFixture Fixture(*this);
	if (!Fixture.Initialize())
	{
		return false;
	}

	const TStrongObjectPtr<UDGWeaponData> WeaponData = MakeWeapon();
	const FDGItemInstanceId W1 = Fixture.AddInstanced(WeaponData.Get());
	TestTrue(TEXT("Setup Set(W1, MainWeapon)"), Fixture.Hub->SetLoadoutEquipment(W1, EDGEquipmentSlot::MainWeapon));
	const TArray<FDGOwnedItemEntry> Before = Fixture.Snapshot();
	Fixture.ResetBroadcastCount();

	// 무효 Id 거부와 상태 보존만 검증한다(IsInstancedItem 분기 검증이 아님).
	ExpectWarning(*this, TEXT("SetLoadoutEquipment: invalid InstanceId"));
	TestFalse(TEXT("Set(InvalidId, MainWeapon)"), Fixture.Hub->SetLoadoutEquipment(FDGItemInstanceId(), EDGEquipmentSlot::MainWeapon));

	Fixture.TestUnchanged(TEXT("After invalid Id"), Before);
	TestEqual(TEXT("Broadcast count"), Fixture.GetBroadcastCount(), 0);

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
