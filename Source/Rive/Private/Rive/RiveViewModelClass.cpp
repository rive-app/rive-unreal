// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "Rive/RiveViewModelClass.h"

#include "Stats/RiveStats.h"
#include "Rive/RiveViewModel.h"
#include "Rive/RiveViewModelSchema.h"

static FProperty* FindMappedProperty(
    const URiveViewModelClass* Class,
    const TMap<FName, FName>& FunctionMap,
    const UFunction* Function)
{
  if (Function == nullptr)
  {
    return nullptr;
  }
  const FName* PropertyName = FunctionMap.Find(Function->GetFName());
  return PropertyName != nullptr ? Class->FindPropertyByName(*PropertyName)
                                 : nullptr;
}

static void AddNativeFunctionOnce(
    UClass* Class,
    FName FunctionName,
    FNativeFuncPtr Pointer)
{
  for (const FNativeFunctionLookup& Lookup : Class->NativeFunctionLookupTable)
  {
    if (Lookup.Name == FunctionName)
    {
      return;
    }
  }
  Class->NativeFunctionLookupTable.Emplace(FunctionName, Pointer);
}

void URiveViewModelClass::Link(FArchive& Ar, bool bRelinkExistingProperties)
{
  Super::Link(Ar, bRelinkExistingProperties);
  RegisterNativeFunctions();
  AssembleReferenceTokenStream(true);
}

FProperty* URiveViewModelClass::FindSetterProperty(
    const UFunction* Function) const
{
  return FindMappedProperty(this, SetterFunctions, Function);
}

FProperty* URiveViewModelClass::FindTriggerProperty(
    const UFunction* Function) const
{
  return FindMappedProperty(this, TriggerFunctions, Function);
}

void URiveViewModelClass::RegisterNativeFunctions()
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModelClass::RegisterNativeFunctions",
      STAT_Rive_URiveViewModelClass_RegisterNativeFunctions);
  for (const TPair<FName, FName>& Pair : SetterFunctions)
  {
    AddNativeFunctionOnce(this, Pair.Key, &execSetGeneratedProperty);
  }
  for (const TPair<FName, FName>& Pair : TriggerFunctions)
  {
    AddNativeFunctionOnce(this, Pair.Key, &execFireGeneratedTrigger);
  }
}

DEFINE_FUNCTION(URiveViewModelClass::execSetGeneratedProperty)
{
  const UFunction* Function = Stack.CurrentNativeFunction;
  const FProperty* Param = CastField<FProperty>(Function->ChildProperties);
  check(Param);

  uint8* Value = static_cast<uint8*>(FMemory_Alloca_Aligned(
      Param->GetElementSize(),
      Param->GetMinAlignment()));
  Param->InitializeValue(Value);
  Stack.StepCompiledIn(Value, Param->GetClass());
  P_FINISH;

  P_NATIVE_BEGIN;
  if (URiveViewModel* ViewModel = Cast<URiveViewModel>(P_THIS_OBJECT))
  {
    ViewModel->SetGeneratedPropertyValue(Function, Value);
  }
  P_NATIVE_END;

  Param->DestroyValue(Value);
}

DEFINE_FUNCTION(URiveViewModelClass::execFireGeneratedTrigger)
{
  const UFunction* Function = Stack.CurrentNativeFunction;
  P_FINISH;

  P_NATIVE_BEGIN;
  if (URiveViewModel* ViewModel = Cast<URiveViewModel>(P_THIS_OBJECT))
  {
    ViewModel->FireGeneratedTrigger(Function);
  }
  P_NATIVE_END;
}

#if WITH_EDITOR
void URiveViewModelClass::AddSetterFunction(
    UFunction* Function,
    FName PropertyName)
{
  SetterFunctions.Add(Function->GetFName(), PropertyName);
  AddNativeFunctionOnce(this, Function->GetFName(), &execSetGeneratedProperty);
}

void URiveViewModelClass::AddTriggerFunction(
    UFunction* Function,
    FName PropertyName)
{
  TriggerFunctions.Add(Function->GetFName(), PropertyName);
  AddNativeFunctionOnce(this, Function->GetFName(), &execFireGeneratedTrigger);
}
#endif
