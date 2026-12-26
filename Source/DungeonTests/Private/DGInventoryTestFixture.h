#pragma once

// Dungeon.Inventory 자동화 테스트 공용 Fixture. Production API만 호출한다.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "DGInventoryTestListener.h"
#include "Engine/World.h"
#include "Features/Inventory/DGHubStorageComponent.h"
#include "Features/Item/Data/DGEquipmentData.h"
#include "Features/Item/Data/DGItemData.h"
#include "Features/Item/Data/DGWeaponData.h"
#include "GameFramework/Actor.h"
#include "Tests/AutomationCommon.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace DGInventoryTests
{
	constexpr EAutomationTestFlags TestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter;

	// 메모리 전용 테스트 DataAsset. 실제 Content 에셋을 로드/수정하지 않는다.
	template <typename TData>
	TStrongObjectPtr<TData> MakeEquipmentData(EDGEquipmentCategory Category, EDGItemType ItemType)
	{
		UPackage* Package = GetTransientPackage();
		TData* Data = NewObject<TData>(Package, MakeUniqueObjectName(Package, TData::StaticClass(), TEXT("DGTestEquipment")), RF_Transient);
		Data->ItemType = ItemType;
		Data->EquipmentCategory = Category;
		Data->MaxStackCount = 1;
		return TStrongObjectPtr<TData>(Data);
	}

	inline TStrongObjectPtr<UDGWeaponData> MakeWeapon() { return MakeEquipmentData<UDGWeaponData>(EDGEquipmentCategory::Weapon, EDGItemType::Weapon); }
	inline TStrongObjectPtr<UDGEquipmentData> MakeArmor() { return MakeEquipmentData<UDGEquipmentData>(EDGEquipmentCategory::Armor, EDGItemType::Equipment); }
	inline TStrongObjectPtr<UDGEquipmentData> MakeAccessory() { return MakeEquipmentData<UDGEquipmentData>(EDGEquipmentCategory::Accessory, EDGItemType::Equipment); }

	// 메모리 전용 스택형(Consumable) 테스트 DataAsset.
	inline TStrongObjectPtr<UDGItemData> MakeStackData(int32 MaxStackCount)
	{
		UPackage* Package = GetTransientPackage();
		UDGItemData* Data = NewObject<UDGItemData>(Package, MakeUniqueObjectName(Package, UDGItemData::StaticClass(), TEXT("DGTestStack")), RF_Transient);
		Data->ItemType = EDGItemType::Consumable;
		Data->MaxStackCount = MaxStackCount;
		return TStrongObjectPtr<UDGItemData>(Data);
	}

	// 예상 Warning을 정확한 발생 횟수로 등록한다. 엔진은 패턴 문자열을 키로 하는 TSet에 저장하므로
	// 같은 패턴은 한 번만 등록하고 횟수로 표현한다. 한 로그 줄이 여러 패턴에 매칭되지 않도록 패턴을 고른다.
	inline void ExpectWarning(FAutomationTestBase& Test, const TCHAR* Message, int32 Occurrences = 1)
	{
		Test.AddExpectedMessagePlain(Message, ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, Occurrences);
	}

	// 테스트 1개 분량의 독립 환경: Test World + 서버 권한 Owner Actor + HubStorageComponent + Broadcast 수신자.
	class FHubFixture
	{
	public:
		explicit FHubFixture(FAutomationTestBase& InTest) : Test(InTest) {}

		~FHubFixture()
		{
			if (Hub && Listener)
			{
				Hub->OnHubStorageChanged.RemoveAll(Listener.Get());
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

			Hub = NewObject<UDGHubStorageComponent>(Owner, TEXT("HubStorageComponent"));
			Hub->RegisterComponent();

			Listener.Reset(NewObject<UDGInventoryTestListener>(GetTransientPackage()));
			Hub->OnHubStorageChanged.AddDynamic(Listener.Get(), &UDGInventoryTestListener::HandleChanged);

			return Test.TestTrue(TEXT("Owner has authority"), Owner->HasAuthority());
		}

		// Production API(AddOwnedItem)로 Instanced Entry를 추가한다. Fixture 준비 단계이므로 Broadcast 횟수는 이후 Reset한다.
		FDGItemInstanceId AddInstanced(UDGEquipmentData* Data)
		{
			FDGOwnedItemEntry Entry;
			Entry.InstanceId = FDGItemInstanceId::NewInstanceId();
			Entry.ItemData = Data;
			Entry.Count = 1;

			if (!Test.TestTrue(TEXT("Fixture AddOwnedItem succeeded"), Hub->AddOwnedItem(Entry)))
			{
				return FDGItemInstanceId();
			}
			return Entry.InstanceId;
		}

		// Production API(AddOwnedItem)로 Stack Entry를 추가한다.
		bool AddStack(UDGItemData* Data, int32 Count)
		{
			FDGOwnedItemEntry Entry;
			Entry.ItemData = Data;
			Entry.Count = Count;
			return Hub->AddOwnedItem(Entry);
		}

		// 스택 수량 조회(없으면 0).
		int32 GetStackCount(UDGItemData* Data) const
		{
			const TSoftObjectPtr<UDGItemData> Key(Data);
			for (const FDGOwnedItemEntry& Entry : Hub->GetOwnedItems())
			{
				if (Entry.IsStackItem() && Entry.ItemData == Key)
				{
					return Entry.Count;
				}
			}
			return 0;
		}

		void ResetBroadcastCount() { Listener->BroadcastCount = 0; }
		int32 GetBroadcastCount() const { return Listener->BroadcastCount; }

		void TestSlot(const TCHAR* What, FDGItemInstanceId InstanceId, EDGEquipmentSlot Expected) const
		{
			FDGOwnedItemEntry Entry;
			if (Test.TestTrue(FString::Printf(TEXT("%s: entry exists"), What), Hub->FindEntryByInstanceId(InstanceId, Entry)))
			{
				Test.TestEqual(FString::Printf(TEXT("%s: LoadoutSlot"), What), Entry.LoadoutSlot, Expected);
			}
		}

		void TestSlotOccupant(const TCHAR* What, EDGEquipmentSlot Slot, FDGItemInstanceId Expected) const
		{
			FDGOwnedItemEntry Entry;
			if (Test.TestTrue(FString::Printf(TEXT("%s: slot occupied"), What), Hub->GetLoadoutItemInSlot(Slot, Entry)))
			{
				Test.TestTrue(FString::Printf(TEXT("%s: occupant InstanceId"), What), Entry.InstanceId == Expected);
			}
		}

		void TestSlotEmpty(const TCHAR* What, EDGEquipmentSlot Slot) const
		{
			FDGOwnedItemEntry Entry;
			Test.TestFalse(FString::Printf(TEXT("%s: slot empty"), What), Hub->GetLoadoutItemInSlot(Slot, Entry));
		}

		TArray<FDGOwnedItemEntry> Snapshot() const { return Hub->GetOwnedItems(); }

		// 실패/no-op 후 OwnedItems 전체가 이전과 동일한지 확인한다.
		void TestUnchanged(const TCHAR* What, const TArray<FDGOwnedItemEntry>& Before) const
		{
			const TArray<FDGOwnedItemEntry>& After = Hub->GetOwnedItems();
			if (!Test.TestEqual(FString::Printf(TEXT("%s: entry count"), What), After.Num(), Before.Num()))
			{
				return;
			}

			for (int32 Index = 0; Index < After.Num(); ++Index)
			{
				const FDGOwnedItemEntry& A = Before[Index];
				const FDGOwnedItemEntry& B = After[Index];
				const bool bSame = A.InstanceId == B.InstanceId && A.ItemData == B.ItemData && A.Count == B.Count
					&& A.LockState == B.LockState && A.LockingSessionId == B.LockingSessionId && A.LoadoutSlot == B.LoadoutSlot;
				Test.TestTrue(FString::Printf(TEXT("%s: entry[%d] unchanged"), What, Index), bSame);
			}
		}

		AActor* GetOwner() const { return Owner; }

		UDGHubStorageComponent* Hub = nullptr;

	private:
		FAutomationTestBase& Test;
		FTestWorldWrapper World;
		AActor* Owner = nullptr;
		TStrongObjectPtr<UDGInventoryTestListener> Listener;
	};
}

#endif // WITH_DEV_AUTOMATION_TESTS
