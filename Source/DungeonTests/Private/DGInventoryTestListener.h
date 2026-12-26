#pragma once

#include "UObject/Object.h"
#include "DGInventoryTestListener.generated.h"

// Dynamic multicast delegate(OnHubStorageChanged 등)의 Broadcast 횟수를 세기 위한 테스트 전용 수신자.
// Dynamic delegate는 UFUNCTION 바인딩만 허용하므로 UObject가 필요하다.
UCLASS(Transient)
class UDGInventoryTestListener : public UObject
{
	GENERATED_BODY()

public:
	UFUNCTION()
	void HandleChanged() { ++BroadcastCount; }

	int32 BroadcastCount = 0;
};
