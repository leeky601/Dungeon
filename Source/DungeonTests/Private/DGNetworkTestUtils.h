#pragma once

// Dungeon.* CQTest 네트워크 테스트 공용 helper (Dedicated Server + Client 2개, 단일 프로세스 PIE).
// DGInventoryNetworkTests.cpp에서 분리했다 — Inventory/Equipment 네트워크 테스트가 같은 준비/관찰 규칙을 공유한다.

#include "CQTest.h"
#include "Components/PIENetworkComponent.h"

#if ENABLE_PIE_NETWORK_TEST

#include "DGInventoryTestFixture.h"
#include "Engine/NetConnection.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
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

#endif // ENABLE_PIE_NETWORK_TEST
