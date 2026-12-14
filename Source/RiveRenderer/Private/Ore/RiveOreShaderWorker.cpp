// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "Ore/RiveOreShaderWorker.h"

#if WITH_EDITOR
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Logs/RiveRendererLog.h"
#include "Misc/Paths.h"
#include "RiveStats.h"
#include "ShaderCompilerCore.h"
#include "ShaderCompilerJobTypes.h"

#if RIVE_ORE_SHADER_WORKER
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Parse.h"
#include "Serialization/MemoryReader.h"
#include "ShaderCompileWorkerUtil.h"
#else
#include "Interfaces/IShaderFormat.h"
#include "Interfaces/ITargetPlatformManagerModule.h"
#endif

DECLARE_CYCLE_STAT(
    TEXT("Ore worker compile"),
    STAT_RiveOre_WorkerCompile,
    STATGROUP_RiveRenderer);

#if RIVE_ORE_SHADER_WORKER
namespace
{
// A worker that runs longer than this is assumed hung and is killed.
constexpr double WorkerTimeoutSeconds = 120.0;

const TCHAR* const InputFileName = TEXT("Ore.in");
const TCHAR* const OutputFileName = TEXT("Ore.out");

// Written to a temporary name and moved into place, so the worker never opens a
// half-written input.
bool WriteWorkerInput(
    const TArray<FShaderCommonCompileJobPtr>& Jobs,
    const FString& Directory)
{
  const FString TempPath = Directory / FGuid::NewGuid().ToString() +
                           TEXT(".tmp");
  TUniquePtr<FArchive> Writer(IFileManager::Get().CreateFileWriter(*TempPath));
  if (!Writer)
  {
    UE_LOG(
        LogRiveRenderer,
        Error,
        TEXT("Ore shader worker: could not write %s"),
        *TempPath);
    return false;
  }

  const bool bWritten = FShaderCompileWorkerUtil::WriteTasks(Jobs, *Writer);
  Writer.Reset();
  return bWritten &&
         IFileManager::Get().Move(*(Directory / InputFileName), *TempPath);
}

// A time to live of 0 makes the worker compile the one input file and exit.
bool RunWorker(const FString& Directory)
{
  const FString WorkerPath = FPaths::ConvertRelativePathToFull(
      FPlatformProcess::GenerateApplicationPath(
          TEXT("ShaderCompileWorker"),
          EBuildConfiguration::Development));
  // Mirrors FShaderCompilingManager::LaunchWorker, minus its
  // -communicatethroughfile, which ShaderCompileWorker never reads.
  TStringBuilder<1024> Parameters;
  Parameters.Appendf(
      TEXT("\"%s/\" %u 0 %s %s -TimeToLive=0 -KeepInput -nothreading "),
      *Directory,
      FPlatformProcess::GetCurrentProcessId(),
      InputFileName,
      OutputFileName);
  FCommandLine::BuildSubprocessCommandLine(
      ECommandLineArgumentFlags::ProgramContext,
      false,
      Parameters);
  FString BaseDir;
  if (FParse::Value(FCommandLine::Get(), TEXT("basedir="), BaseDir))
  {
    Parameters.Appendf(TEXT(" -basedir=\"%s\""), *BaseDir);
  }
  if (FParse::Value(FCommandLine::Get(), TEXT("BaseFromWorkingDir="), BaseDir))
  {
    Parameters.Appendf(TEXT(" -BaseFromWorkingDir=\"%s\""), *BaseDir);
  }

  FProcHandle Worker = FPlatformProcess::CreateProc(
      *WorkerPath,
      *Parameters,
      true,
      true,
      true,
      nullptr,
      -1,
      nullptr,
      nullptr);
  if (!Worker.IsValid())
  {
    UE_LOG(
        LogRiveRenderer,
        Error,
        TEXT("Ore shader worker: could not launch %s"),
        *WorkerPath);
    return false;
  }

  const double Deadline = FPlatformTime::Seconds() + WorkerTimeoutSeconds;
  while (FPlatformProcess::IsProcRunning(Worker))
  {
    if (FPlatformTime::Seconds() > Deadline)
    {
      UE_LOG(
          LogRiveRenderer,
          Error,
          TEXT("Ore shader worker timed out after %.0f s and was killed"),
          WorkerTimeoutSeconds);
      FPlatformProcess::TerminateProc(Worker, true);
      FPlatformProcess::WaitForProc(Worker);
      FPlatformProcess::CloseProc(Worker);
      return false;
    }
    FPlatformProcess::Sleep(0.01f);
  }
  FPlatformProcess::CloseProc(Worker);
  return true;
}

// The output header as ReadTasks reads it: version, file size, then
// FShaderCompileWorkerDiagnostics (two int32s and three doubles). A crashed
// worker follows it with four int32 counts and its crash strings.
constexpr int64 HeaderBytes = sizeof(int32) + sizeof(int64) +
                              sizeof(int32) * 2 + sizeof(double) * 3;
constexpr int64 CrashCountBytes = sizeof(int32) * 4;

bool HasBytes(FArchive& Reader, int64 Count)
{
  return !Reader.IsError() && Count >= 0 &&
         Reader.TotalSize() - Reader.Tell() >= Count;
}

// Fails, reading nothing, if Length is negative or runs past the output.
bool ReadWorkerString(FArchive& Reader, int32 Length, FString& Out)
{
  if (Length < 0 || !HasBytes(Reader, int64(Length) * sizeof(TCHAR)))
  {
    return false;
  }
  TArray<TCHAR> Characters;
  Characters.SetNumZeroed(Length + 1);
  Reader.Serialize(Characters.GetData(), Length * sizeof(TCHAR));
  Out = Characters.GetData();
  return !Reader.IsError();
}

void LogWorkerCrash(FArchive& Reader, int32 ErrorCode)
{
  int32 NumProcessedJobs = 0;
  int32 CallstackLength = 0;
  int32 ExceptionLength = 0;
  int32 HostnameLength = 0;
  FString Callstack;
  FString Exception;
  if (!HasBytes(Reader, CrashCountBytes))
  {
    Exception = TEXT("no crash details in its output");
  }
  else
  {
    Reader << NumProcessedJobs << CallstackLength << ExceptionLength
           << HostnameLength;
    if (!ReadWorkerString(Reader, CallstackLength, Callstack) ||
        !ReadWorkerString(Reader, ExceptionLength, Exception))
    {
      Callstack.Reset();
      Exception = TEXT("its crash details are truncated");
    }
  }

  UE_LOG(
      LogRiveRenderer,
      Error,
      TEXT("Ore shader worker failed (error %d): %s\n%s"),
      ErrorCode,
      *Exception,
      *Callstack);
}

// FShaderCompileWorkerUtil::ReadTasks closes the editor on a crashed or
// mismatched worker, so the header is checked here first and those cases only
// fail the compile.
bool ReadWorkerOutput(
    const TArray<FShaderCommonCompileJobPtr>& Jobs,
    const FString& Directory)
{
  TArray<uint8> Bytes;
  if (!FFileHelper::LoadFileToArray(
          Bytes,
          *(Directory / OutputFileName),
          FILEREAD_Silent) ||
      Bytes.IsEmpty())
  {
    UE_LOG(
        LogRiveRenderer,
        Error,
        TEXT("Ore shader worker exited without output"));
    return false;
  }

  FMemoryReader Reader(Bytes);
  if (!HasBytes(Reader, HeaderBytes))
  {
    UE_LOG(
        LogRiveRenderer,
        Error,
        TEXT("Ore shader worker output is %d bytes, too short for its header"),
        Bytes.Num());
    return false;
  }

  int32 Version = 0;
  int64 Size = 0;
  FShaderCompileWorkerDiagnostics Diagnostics;
  Reader << Version;
  if (Version != ShaderCompileWorkerOutputVersion)
  {
    UE_LOG(
        LogRiveRenderer,
        Error,
        TEXT("Ore shader worker wrote output version %d, expected %d"),
        Version,
        ShaderCompileWorkerOutputVersion);
    return false;
  }

  Reader << Size << Diagnostics;
  if (Reader.IsError() || Size > Bytes.Num())
  {
    UE_LOG(
        LogRiveRenderer,
        Error,
        TEXT("Ore shader worker output is truncated"));
    return false;
  }

  if (Diagnostics.ErrorCode != FSCWErrorCode::Success)
  {
    LogWorkerCrash(Reader, Diagnostics.ErrorCode);
    return false;
  }

  Reader.Seek(0);
  const bool bRead = FShaderCompileWorkerUtil::ReadTasks(
                         Jobs,
                         Reader,
                         nullptr) == FSCWErrorCode::Success;
  if (!bRead || Reader.IsError())
  {
    UE_LOG(
        LogRiveRenderer,
        Error,
        TEXT("Ore shader worker output could not be read"));
    return false;
  }
  return true;
}
} // namespace
#endif // RIVE_ORE_SHADER_WORKER

bool CompileOreJobsInWorker(TConstArrayView<FShaderCompileJob*> Jobs)
{
  SCOPE_CYCLE_COUNTER(STAT_RiveOre_WorkerCompile);

  if (Jobs.IsEmpty())
  {
    return true;
  }

#if !RIVE_ORE_SHADER_WORKER
  const FString WorkingDirectory(FPlatformProcess::ShaderDir());
  for (FShaderCompileJob* Job : Jobs)
  {
    TArray<const IShaderFormat*> Formats;
    Formats.Add(GetTargetPlatformManagerRef().FindShaderFormat(
        Job->Input.ShaderFormat));
    CompileShader(Formats, *Job, WorkingDirectory);
  }
  return true;
#else
  TArray<FShaderCommonCompileJobPtr> Queued;
  for (FShaderCompileJob* Job : Jobs)
  {
    Queued.Add(Job);
  }

  const FString Directory = FPaths::ConvertRelativePathToFull(
      FPaths::ProjectIntermediateDir() / TEXT("RiveOreSCW") /
      FGuid::NewGuid().ToString());
  IFileManager::Get().MakeDirectory(*Directory, true);

  const double Start = FPlatformTime::Seconds();
  const bool bCompiled = WriteWorkerInput(Queued, Directory) &&
                         RunWorker(Directory) &&
                         ReadWorkerOutput(Queued, Directory);
  IFileManager::Get().DeleteDirectory(*Directory, false, true);

  if (bCompiled)
  {
    UE_LOG(
        LogRiveRenderer,
        Display,
        TEXT("Compiled %d Ore shader(s) in ShaderCompileWorker in %.0f ms"),
        Jobs.Num(),
        (FPlatformTime::Seconds() - Start) * 1000.0);
  }
  return bCompiled;
#endif // RIVE_ORE_SHADER_WORKER
}
#endif // WITH_EDITOR
