// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "UObject/Class.h"
#include "RiveViewModelClass.generated.h"

class URiveViewModelSchema;

// A view model class built directly from a URiveViewModelSchema, with no
// Blueprint behind it. Generated setter and trigger functions share the
// native thunks below and are resolved through the function maps.
UCLASS()
class RIVE_API URiveViewModelClass : public UClass
{
  GENERATED_BODY()

public:
  virtual void Link(FArchive& Ar, bool bRelinkExistingProperties) override;

  URiveViewModelSchema* GetSchema() const { return Schema; }

  const TArray<FName>& GetFieldNotifies() const { return FieldNotifies; }

  FProperty* FindSetterProperty(const UFunction* Function) const;

  FProperty* FindTriggerProperty(const UFunction* Function) const;

  DECLARE_FUNCTION(execSetGeneratedProperty);
  DECLARE_FUNCTION(execFireGeneratedTrigger);

#if WITH_EDITOR
  void AddFieldNotify(FName PropertyName) { FieldNotifies.Add(PropertyName); }

  void AddSetterFunction(UFunction* Function, FName PropertyName);

  void AddTriggerFunction(UFunction* Function, FName PropertyName);

  void SetSchema(URiveViewModelSchema* InSchema) { Schema = InSchema; }
#endif

private:
  void RegisterNativeFunctions();

  UPROPERTY()
  TObjectPtr<URiveViewModelSchema> Schema;

  UPROPERTY()
  TArray<FName> FieldNotifies;

  UPROPERTY()
  TMap<FName, FName> SetterFunctions;

  UPROPERTY()
  TMap<FName, FName> TriggerFunctions;
};
