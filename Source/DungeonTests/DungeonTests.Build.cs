using System.IO;
using UnrealBuildTool;

// Editor 전용 자동화 테스트 모듈. Dungeon.uproject에서 Type = "Editor"로 등록되어 Game/Server/Shipping
// 타깃에는 컴파일되지 않는다. Production 모듈(Dungeon)은 이 모듈에 의존하지 않는다.
public class DungeonTests : ModuleRules
{
	public DungeonTests(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		// Dungeon 모듈은 Public 폴더 없이 ModuleDirectory 기준 include를 사용하므로, 테스트 모듈 쪽에서만 경로를 추가한다.
		PrivateIncludePaths.Add(Path.Combine(ModuleDirectory, "..", "Dungeon"));

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"GameplayTags",
			"Dungeon",
			// A4: CQTest FPIENetworkComponent(PIE Dedicated Server + Client 네트워크 테스트)
			"CQTest",
			"UnrealEd"
		});

		// PIENetworkComponent.h가 Iris 헤더를 include하므로 엔진 CQTest 모듈과 동일하게 Iris 지원을 설정한다.
		SetupIrisSupport(Target);
	}
}
