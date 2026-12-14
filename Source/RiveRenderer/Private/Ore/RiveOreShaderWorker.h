// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#if WITH_EDITOR
#include "Containers/ArrayView.h"
#include "Misc/EngineVersionComparison.h"

class FShaderCompileJob;

// FShaderCompileWorkerUtil, which the worker path needs, first shipped in 5.7.
#define RIVE_ORE_SHADER_WORKER !UE_VERSION_OLDER_THAN(5, 7, 0)

// Compiles preprocessed jobs, filling each job's Output. DXC writes to freed
// memory inside the editor, so from 5.7 they compile in a ShaderCompileWorker;
// older engines compile in-process. False if the worker failed or timed out.
bool CompileOreJobsInWorker(TConstArrayView<FShaderCompileJob*> Jobs);
#endif
