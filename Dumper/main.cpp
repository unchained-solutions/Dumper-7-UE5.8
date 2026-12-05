#include <Windows.h>
#include <iostream>
#include <chrono>
#include <fstream>
#include <cstdio>
#include <TlHelp32.h>
#include <vector>

FILE* g_LogFile = nullptr;

/*
 * The game keeps running while the SDK is written. Since ARK: Survival Ascended v98 the process dies at the main menu
 * with an Unreal "GPU Crash dump Triggered" after ~30s, taking the half-written SDK with it (and GC can move objects
 * under the dumper at any time). Freezing every other thread for the duration of the generation avoids both.
 */
static std::vector<HANDLE> SuspendOtherThreads()
{
	std::vector<HANDLE> Suspended;

	const DWORD Pid = GetCurrentProcessId();
	const DWORD Tid = GetCurrentThreadId();

	/* Hold the process-heap lock while suspending so no thread gets frozen inside HeapAlloc/HeapFree; this DLL's CRT allocates from that heap. */
	HANDLE Heap = GetProcessHeap();
	HeapLock(Heap);

	HANDLE Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (Snapshot != INVALID_HANDLE_VALUE)
	{
		THREADENTRY32 Entry{};
		Entry.dwSize = sizeof(Entry);

		if (Thread32First(Snapshot, &Entry))
		{
			do
			{
				if (Entry.th32OwnerProcessID != Pid || Entry.th32ThreadID == Tid)
					continue;

				HANDLE Thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, Entry.th32ThreadID);
				if (!Thread)
					continue;

				if (SuspendThread(Thread) == static_cast<DWORD>(-1))
				{
					CloseHandle(Thread);
					continue;
				}

				Suspended.push_back(Thread);
			} while (Thread32Next(Snapshot, &Entry));
		}

		CloseHandle(Snapshot);
	}

	HeapUnlock(Heap);

	return Suspended;
}

static void ResumeThreads(std::vector<HANDLE>& Threads)
{
	for (HANDLE Thread : Threads)
	{
		ResumeThread(Thread);
		CloseHandle(Thread);
	}

	Threads.clear();
}

#include "Generators/CppGenerator.h"
#include "Generators/MappingGenerator.h"
#include "Generators/IDAMappingGenerator.h"
#include "Generators/DumpspaceGenerator.h"

#include "Generators/Generator.h"

enum class EFortToastType : uint8
{
    Default                                  = 0,
    Subdued                                  = 1,
    Impactful                                = 2,
    Lock                                     = 3,
    EFortToastType_MAX                       = 4,
};

DWORD MainThread(HMODULE Module)
{
	AllocConsole();
	FILE* Dummy;
	freopen_s(&Dummy, "CONIN$", "r", stdin);
	freopen_s(&Dummy, "CONOUT$", "w", stderr);
	std::cerr.clear(); // clear internal error flags on cerr after redirect
	std::cerr << std::boolalpha << std::hex;

	char logPath[MAX_PATH];
	GetModuleFileNameA(nullptr, logPath, MAX_PATH);
	char* lastSlash = strrchr(logPath, '\\');
	if (lastSlash) *(lastSlash + 1) = '\0';
	strcat_s(logPath, "Dumper7_debug.log");
	fopen_s(&g_LogFile, logPath, "w");
	if (g_LogFile)
	{
		fprintf(g_LogFile, "Dumper-7 UE5.8 Debug Log\n");
		fprintf(g_LogFile, "Log path: %s\n\n", logPath);
		fflush(g_LogFile);
	}

	std::cerr << "Initializing [Dumper-7 UE5.8]\n";
	std::cerr << "Debug log: " << logPath << "\n";

	Settings::Config::Load();
	Settings::Config::DelayDumperStart();

	std::cerr << "Started Generation [Dumper-7 UE5.8]!\n";
	auto DumpStartTime = std::chrono::high_resolution_clock::now();

	Generator::InitEngineCore();
	Generator::InitInternal();

	FetchGameNameAndVersion();

	std::cerr << "GameName: " << Settings::Generator::GameName << "\n";
	std::cerr << "GameVersion: " << Settings::Generator::GameVersion << "\n\n";

	std::cerr << "FolderName: " << (Settings::Generator::GameVersion + '-' + Settings::Generator::GameName) << "\n\n";

	std::vector<HANDLE> FrozenThreads;

	if (Settings::Config::bSuspendGameThreads)
	{
		FrozenThreads = SuspendOtherThreads();
		std::cerr << std::dec << "Suspended " << FrozenThreads.size() << " game threads for the duration of the dump (the game window will appear frozen).\n\n" << std::hex;
		if (g_LogFile) { fprintf(g_LogFile, "[Main] Suspended %zu game threads\n", FrozenThreads.size()); fflush(g_LogFile); }
	}

	Generator::Generate<CppGenerator>();
	Generator::Generate<MappingGenerator>();
	Generator::Generate<IDAMappingGenerator>();
	Generator::Generate<DumpspaceGenerator>();

	if (!FrozenThreads.empty())
	{
		ResumeThreads(FrozenThreads);
		std::cerr << "Resumed game threads.\n";
		if (g_LogFile) { fprintf(g_LogFile, "[Main] Resumed game threads\n"); fflush(g_LogFile); }
	}

	auto DumpFinishTime = std::chrono::high_resolution_clock::now();

	std::chrono::duration<double, std::milli> DumpTime = DumpFinishTime - DumpStartTime;

	std::cerr << "\n\nGenerating SDK took (" << DumpTime.count() << "ms)\n\n\n";

	if (Settings::Debug::bExecuteSDKTestScript)
	{
		/* Executes a python script to test if the SDK compiles correctly. */
		CppGenerator::ExecuteSDKCompilationTestScript();
	}

	std::cerr << "\n\nPress F6 to unload\n\n\n";

	while (true)
	{
		if (GetAsyncKeyState(VK_F6) & 1 || Settings::Config::bShouldAutoUnload)
		{
			std::cerr << "\nUnloaded [Dumper-7 UE5.8]\n";

			fclose(stderr);
			if (Dummy) 
			{
				fclose(Dummy);
			}
			FreeConsole();

			FreeLibraryAndExitThread(Module, 0);
		}

		Sleep(100);
	}

	return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID lpReserved)
{
	switch (reason)
	{
	case DLL_PROCESS_ATTACH:
		CreateThread(0, 0, (LPTHREAD_START_ROUTINE)MainThread, hModule, 0, 0);
		break;
	}
	
	return TRUE;
}
