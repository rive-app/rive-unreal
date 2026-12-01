// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "Stats/Stats.h"

DECLARE_STATS_GROUP(TEXT("Rive"), STATGROUP_Rive, STATCAT_Advanced);

// A STATGROUP_Rive cycle counter plus a named event for Insights.
#define RIVE_SCOPE_COUNTER(Name, Stat)                                         \
  SCOPED_NAMED_EVENT_TEXT(TEXT(Name), FColor::White);                          \
  DECLARE_SCOPE_CYCLE_COUNTER(TEXT(Name), Stat, STATGROUP_Rive)
