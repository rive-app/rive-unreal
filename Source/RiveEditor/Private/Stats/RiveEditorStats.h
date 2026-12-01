// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "Stats/Stats.h"

DECLARE_STATS_GROUP(TEXT("RiveEditor"), STATGROUP_RiveEditor, STATCAT_Advanced);

// A STATGROUP_RiveEditor cycle counter plus a named event for Insights.
#define RIVE_EDITOR_SCOPE_COUNTER(Name, Stat)                                  \
  SCOPED_NAMED_EVENT_TEXT(TEXT(Name), FColor::White);                          \
  DECLARE_SCOPE_CYCLE_COUNTER(TEXT(Name), Stat, STATGROUP_RiveEditor)
