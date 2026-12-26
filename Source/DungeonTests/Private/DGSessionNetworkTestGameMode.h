#pragma once

#include "GameFramework/GameModeBase.h"
#include "Gameplay/Player/DGPlayerState.h"
#include "DGSessionNetworkTestGameMode.generated.h"

// A4 네트워크 테스트 전용 GameMode. Production ADGGameMode는 PlayerStateClass를 C++에서 지정하지 않으므로
// (BP_DGGameMode가 지정), 실제 ADGPlayerState(SessionInventoryComponent 소유)를 사용하도록 PlayerStateClass만 지정한다.
// 세션 상태 전이 등 다른 게임 흐름은 포함하지 않는다.
UCLASS(NotBlueprintable, HideDropdown)
class ADGSessionNetworkTestGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ADGSessionNetworkTestGameMode()
	{
		PlayerStateClass = ADGPlayerState::StaticClass();
	}
};
