#pragma once

#include "GameFramework/PlayerState.h"
#include "AbilitySystemInterface.h"
#include "DGPlayerState.generated.h"

class UDGAbilitySystemComponent;
class UDGAttributeSet;
class UDGSessionProgressComponent;
class UDGSessionInventoryComponent;
class UDGEquipmentComponent;

UCLASS()
class DUNGEON_API ADGPlayerState : public APlayerState, public IAbilitySystemInterface
{
	GENERATED_BODY()

public:
	ADGPlayerState();

	virtual UAbilitySystemComponent* GetAbilitySystemComponent() const override;

	UDGAbilitySystemComponent* GetDGAbilitySystemComponent() const { return AbilitySystemComponent; }
	const UDGAttributeSet* GetAttributeSet() const { return AttributeSet; }
	UDGSessionProgressComponent* GetSessionProgressComponent() const { return SessionProgressComponent; }
	UDGSessionInventoryComponent* GetSessionInventoryComponent() const { return SessionInventoryComponent; }
	UDGEquipmentComponent* GetEquipmentComponent() const { return EquipmentComponent; }

private:
	UPROPERTY(VisibleAnywhere, Category="GAS")
	TObjectPtr<UDGAbilitySystemComponent> AbilitySystemComponent;

	UPROPERTY()
	TObjectPtr<UDGAttributeSet> AttributeSet;

	UPROPERTY(VisibleAnywhere, Category="Session")
	TObjectPtr<UDGSessionProgressComponent> SessionProgressComponent;

	UPROPERTY(VisibleAnywhere, Category="Session")
	TObjectPtr<UDGSessionInventoryComponent> SessionInventoryComponent;

	// 던전 Runtime Equipment. 장착 대상은 같은 PlayerState의 SessionInventoryComponent LoadoutItems다.
	UPROPERTY(VisibleAnywhere, Category="Equipment")
	TObjectPtr<UDGEquipmentComponent> EquipmentComponent;
};
