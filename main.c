/*
* (C) 2026 badasahog. All Rights Reserved
*
* The above copyright notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <shellscalingapi.h>

#include "initguid.h"

#include <d3d12.h>
#include <dxgi1_6.h>

#ifdef _DEBUG
#include <dxgidebug.h>
#endif

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>

#pragma comment(linker, "/DEFAULTLIB:D3d12.lib")
#pragma comment(linker, "/DEFAULTLIB:Shcore.lib")
#pragma comment(linker, "/DEFAULTLIB:DXGI.lib")
#pragma comment(linker, "/DEFAULTLIB:dxguid.lib")

__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
__declspec(dllexport) UINT D3D12SDKVersion = 715;
__declspec(dllexport) const char* D3D12SDKPath = ".\\D3D12\\";

HANDLE ConsoleHandle;
ID3D12Device10* Device;

inline void THROW_ON_FAIL_IMPL(HRESULT hr, int line)
{
	if (hr == 0x887A0005)//device removed
	{
		THROW_ON_FAIL_IMPL(ID3D12Device10_GetDeviceRemovedReason(Device), line);
	}

	if (FAILED(hr))
	{
		LPWSTR messageBuffer;
		DWORD formattedErrorLength = FormatMessageW(
			FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
			NULL,
			hr,
			MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US),
			(LPWSTR)&messageBuffer,
			0,
			NULL
		);

		if (formattedErrorLength == 0)
			WriteConsoleA(ConsoleHandle, "an error occured, unable to retrieve error message\n", 51, NULL, NULL);
		else
		{
			WriteConsoleA(ConsoleHandle, "an error occured: ", 18, NULL, NULL);
			WriteConsoleW(ConsoleHandle, messageBuffer, formattedErrorLength, NULL, NULL);
			WriteConsoleA(ConsoleHandle, "\n", 1, NULL, NULL);
			LocalFree(messageBuffer);
		}

		char buffer[50];
		int stringlength = _snprintf_s(buffer, 50, _TRUNCATE, "error code: 0x%X\nlocation:line %i\n", hr, line);
		WriteConsoleA(ConsoleHandle, buffer, stringlength, NULL, NULL);

		RaiseException(0, EXCEPTION_NONCONTINUABLE, 0, NULL);
	}
}

#define THROW_ON_FAIL(x) THROW_ON_FAIL_IMPL(x, __LINE__)

#define THROW_ON_FALSE(x) if((x) == FALSE) THROW_ON_FAIL(HRESULT_FROM_WIN32(GetLastError()))

#define VALIDATE_HANDLE(x) if((x) == NULL || (x) == INVALID_HANDLE_VALUE) THROW_ON_FAIL(HRESULT_FROM_WIN32(GetLastError()))

static const wchar_t* const PROGRAM_NAME = L"MeshNodeProgram";

static const bool bWarp = false;

#define BUFFER_COUNT 3
#define WM_INIT (WM_USER + 1)

static const DXGI_FORMAT RTV_FORMAT = DXGI_FORMAT_R8G8B8A8_UNORM;

struct DxObjects
{
	IDXGISwapChain3* SwapChain;
	ID3D12Resource* RenderTargets[BUFFER_COUNT];

	UINT RtvDescriptorSize;

	D3D12_CPU_DESCRIPTOR_HANDLE RtvHandle;

	ID3D12CommandAllocator* CommandAllocator;
	ID3D12CommandQueue* CommandQueue;
	ID3D12GraphicsCommandList10* CommandList;

	ID3D12RootSignature* GlobalRootSignature;

	D3D12_SET_PROGRAM_DESC SetProgramDesc;

	ID3D12Fence* Fence[BUFFER_COUNT];
	HANDLE FenceEvent;
	UINT64 FenceValue[BUFFER_COUNT];
	UINT FrameIndex;
};

inline void WaitForPreviousFrame(struct DxObjects* restrict DxObjects);

LRESULT CALLBACK PreInitProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK IdleProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK WndProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam);

int main()
{
	ConsoleHandle = GetStdHandle(STD_OUTPUT_HANDLE);

	THROW_ON_FAIL(SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE));

	HINSTANCE Instance = GetModuleHandleW(NULL);

	HICON Icon = LoadIconW(NULL, IDI_APPLICATION);
	HCURSOR Cursor = LoadCursorW(NULL, IDC_ARROW);

	WNDCLASSEX WindowClass = { 0 };
	WindowClass.cbSize = sizeof(WNDCLASSEXW);
	WindowClass.style = CS_HREDRAW | CS_VREDRAW;
	WindowClass.lpfnWndProc = PreInitProc;
	WindowClass.cbClsExtra = 0;
	WindowClass.cbWndExtra = 0;
	WindowClass.hInstance = Instance;
	WindowClass.hIcon = Icon;
	WindowClass.hCursor = Cursor;
	WindowClass.hbrBackground = (HBRUSH)(COLOR_WINDOW + 2);
	WindowClass.lpszMenuName = NULL;
	WindowClass.lpszClassName = L"Hello Mesh Nodes";
	WindowClass.hIconSm = Icon;
	RegisterClassExW(&WindowClass);

	RECT WindowRect = {
		0,
		0,
		720,
		720
	};

	AdjustWindowRect(&WindowRect, WS_OVERLAPPED, FALSE);

	HWND Window = CreateWindowExW(
		0L,
		WindowClass.lpszClassName,
		L"Mesh Node Sample",
		WS_OVERLAPPEDWINDOW,
		CW_USEDEFAULT,
		CW_USEDEFAULT,
		WindowRect.right - WindowRect.left,
		WindowRect.bottom - WindowRect.top,
		NULL,
		NULL,
		Instance,
		NULL);

	THROW_ON_FALSE(ShowWindow(Window, SW_SHOW));

	{
		UUID ExperimentalFeatures[2] = { D3D12ExperimentalShaderModels, D3D12StateObjectsExperiment };
		THROW_ON_FAIL(D3D12EnableExperimentalFeatures(ARRAYSIZE(ExperimentalFeatures), ExperimentalFeatures, NULL, NULL));
	}

#ifdef _DEBUG
	ID3D12Debug6* DebugController;

	{
		ID3D12Debug* DebugControllerV1;
		THROW_ON_FAIL(D3D12GetDebugInterface(&IID_ID3D12Debug, &DebugControllerV1));
		THROW_ON_FAIL(ID3D12Debug_QueryInterface(DebugControllerV1, &IID_ID3D12Debug6, &DebugController));
		THROW_ON_FAIL(ID3D12Debug_Release(DebugControllerV1));
	}

	ID3D12Debug6_EnableDebugLayer(DebugController);
	ID3D12Debug6_SetEnableSynchronizedCommandQueueValidation(DebugController, TRUE);
	ID3D12Debug6_SetGPUBasedValidationFlags(DebugController, D3D12_GPU_BASED_VALIDATION_FLAGS_DISABLE_STATE_TRACKING);
	ID3D12Debug6_SetEnableGPUBasedValidation(DebugController, TRUE);
#endif

	IDXGIFactory6* Factory;
#ifdef _DEBUG
	THROW_ON_FAIL(CreateDXGIFactory2(DXGI_CREATE_FACTORY_DEBUG, &IID_IDXGIFactory6, &Factory));
#else
	THROW_ON_FAIL(CreateDXGIFactory2(0, &IID_IDXGIFactory6, &Factory));
#endif

	IDXGIAdapter1* Adapter;
	if (bWarp)
	{
		THROW_ON_FAIL(IDXGIFactory6_EnumWarpAdapter(Factory, &IID_IDXGIAdapter1, &Adapter));
	}
	else
	{
		THROW_ON_FAIL(IDXGIFactory6_EnumAdapterByGpuPreference(Factory, 0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, &IID_IDXGIAdapter1, &Adapter));
	}

	THROW_ON_FAIL(D3D12CreateDevice(Adapter, D3D_FEATURE_LEVEL_12_2, &IID_ID3D12Device10, &Device));
	THROW_ON_FAIL(IDXGIAdapter1_Release(Adapter));

#ifdef _DEBUG
	ID3D12InfoQueue* InfoQueue;
	THROW_ON_FAIL(ID3D12Device10_QueryInterface(Device, &IID_ID3D12InfoQueue, &InfoQueue));

	THROW_ON_FAIL(ID3D12InfoQueue_SetBreakOnSeverity(InfoQueue, D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE));
	THROW_ON_FAIL(ID3D12InfoQueue_SetBreakOnSeverity(InfoQueue, D3D12_MESSAGE_SEVERITY_ERROR, TRUE));
	THROW_ON_FAIL(ID3D12InfoQueue_SetBreakOnSeverity(InfoQueue, D3D12_MESSAGE_SEVERITY_WARNING, TRUE));
#endif

	struct DxObjects DxObjects = { 0 };

	{
		D3D12_COMMAND_QUEUE_DESC QueueDesc = { 0 };
		QueueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
		QueueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
		QueueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
		THROW_ON_FAIL(ID3D12Device10_CreateCommandQueue(Device, &QueueDesc, &IID_ID3D12CommandQueue, &DxObjects.CommandQueue));
	}
	
	{
		DXGI_SWAP_CHAIN_DESC SwapChainDesc = { 0 };
		SwapChainDesc.BufferDesc.Width = 1;
		SwapChainDesc.BufferDesc.Height = 1;
		SwapChainDesc.BufferDesc.Format = RTV_FORMAT;
		SwapChainDesc.SampleDesc.Count = 1;
		SwapChainDesc.SampleDesc.Quality = 0;
		SwapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		SwapChainDesc.BufferCount = BUFFER_COUNT;
		SwapChainDesc.OutputWindow = Window;
		SwapChainDesc.Windowed = TRUE;
		SwapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		SwapChainDesc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
		THROW_ON_FAIL(IDXGIFactory6_CreateSwapChain(Factory, DxObjects.CommandQueue, &SwapChainDesc, &DxObjects.SwapChain));
	}

	THROW_ON_FAIL(IDXGIFactory6_MakeWindowAssociation(Factory, Window, DXGI_MWA_NO_ALT_ENTER));
	THROW_ON_FAIL(IDXGIFactory6_Release(Factory));

	DxObjects.FrameIndex = IDXGISwapChain3_GetCurrentBackBufferIndex(DxObjects.SwapChain);

	ID3D12DescriptorHeap* RenderViewDescriptorHeap;

	{
		D3D12_DESCRIPTOR_HEAP_DESC RtvHeapDesc = { 0 };
		RtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		RtvHeapDesc.NumDescriptors = BUFFER_COUNT;
		RtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
		THROW_ON_FAIL(ID3D12Device10_CreateDescriptorHeap(Device, &RtvHeapDesc, &IID_ID3D12DescriptorHeap, &RenderViewDescriptorHeap));
	}

	DxObjects.RtvDescriptorSize = ID3D12Device10_GetDescriptorHandleIncrementSize(Device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
	
	ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(RenderViewDescriptorHeap, &DxObjects.RtvHandle);

	THROW_ON_FAIL(ID3D12Device10_CreateCommandAllocator(Device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, &DxObjects.CommandAllocator));

	THROW_ON_FAIL(ID3D12Device10_CreateCommandList(Device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, DxObjects.CommandAllocator, NULL, &IID_ID3D12GraphicsCommandList10, &DxObjects.CommandList));

	THROW_ON_FAIL(ID3D12GraphicsCommandList10_Close(DxObjects.CommandList));

	for (int i = 0; i < BUFFER_COUNT; i++)
	{
		THROW_ON_FAIL(ID3D12Device10_CreateFence(Device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, &DxObjects.Fence[i]));
		DxObjects.FenceValue[i] = 0;
	}

	DxObjects.FenceEvent = CreateEventW(NULL, FALSE, FALSE, NULL);

	{
		D3D12_VERSIONED_ROOT_SIGNATURE_DESC  RootSignatureDesc = { 0 };
		RootSignatureDesc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
		RootSignatureDesc.Desc_1_1.NumParameters = 0;
		RootSignatureDesc.Desc_1_1.pParameters = NULL;
		RootSignatureDesc.Desc_1_1.NumStaticSamplers = 0;
		RootSignatureDesc.Desc_1_1.pStaticSamplers = NULL;
		RootSignatureDesc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

		ID3D10Blob* Signature;
		THROW_ON_FAIL(D3D12SerializeVersionedRootSignature(&RootSignatureDesc, &Signature, NULL));
		THROW_ON_FAIL(ID3D12Device10_CreateRootSignature(Device, 0, ID3D10Blob_GetBufferPointer(Signature), ID3D10Blob_GetBufferSize(Signature), &IID_ID3D12RootSignature, &DxObjects.GlobalRootSignature));
		ID3D10Blob_Release(Signature);
	}

	{
		D3D12_FEATURE_DATA_D3D12_OPTIONS21 Options = { 0 };
		THROW_ON_FAIL(ID3D12Device10_CheckFeatureSupport(Device, D3D12_FEATURE_D3D12_OPTIONS21, &Options, sizeof(Options)));

		if (Options.WorkGraphsTier < D3D12_WORK_GRAPHS_TIER_1_1)
		{
			THROW_ON_FAIL(E_FAIL);
		}
	}

	ID3D12StateObject* StateObject;

	{
		HANDLE LibShaderFile = CreateFileW(L"LibShader.cso", GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		VALIDATE_HANDLE(LibShaderFile);

		LONGLONG LibShaderFileSize;
		THROW_ON_FALSE(GetFileSizeEx(LibShaderFile, &LibShaderFileSize));

		HANDLE LibShaderFileMap = CreateFileMappingW(LibShaderFile, NULL, PAGE_READONLY, 0, 0, NULL);
		VALIDATE_HANDLE(LibShaderFileMap);

		const void* LibShaderFilePtr = MapViewOfFile(LibShaderFileMap, FILE_MAP_READ, 0, 0, 0);


		HANDLE PixelShaderFile = CreateFileW(L"PixelShader.cso", GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		VALIDATE_HANDLE(PixelShaderFile);

		LONGLONG PixelShaderFileSize;
		THROW_ON_FALSE(GetFileSizeEx(PixelShaderFile, &PixelShaderFileSize));

		HANDLE PixelShaderFileMap = CreateFileMappingW(PixelShaderFile, NULL, PAGE_READONLY, 0, 0, NULL);
		VALIDATE_HANDLE(PixelShaderFileMap);

		const void* PixelShaderFilePtr = MapViewOfFile(PixelShaderFileMap, FILE_MAP_READ, 0, 0, 0);

		D3D12_STATE_SUBOBJECT StateSubobjects[9] = { 0 };

		D3D12_STATE_OBJECT_CONFIG StateObjectConfig = { 0 };
		StateObjectConfig.Flags = D3D12_STATE_OBJECT_FLAG_WORK_GRAPHS_USE_GRAPHICS_STATE_FOR_GLOBAL_ROOT_SIGNATURE;

		StateSubobjects[0].Type = D3D12_STATE_SUBOBJECT_TYPE_STATE_OBJECT_CONFIG;
		StateSubobjects[0].pDesc = &StateObjectConfig;


		D3D12_GLOBAL_ROOT_SIGNATURE GlobalRootSignatureSubobject = { 0 };
		GlobalRootSignatureSubobject.pGlobalRootSignature = DxObjects.GlobalRootSignature;

		StateSubobjects[1].Type = D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE;
		StateSubobjects[1].pDesc = &GlobalRootSignatureSubobject;


		D3D12_NODE_ID NodeID = { 0 };
		NodeID.Name = L"TriangleMeshNode";
		NodeID.ArrayIndex = 0;

		D3D12_MESH_LAUNCH_OVERRIDES MeshLaunchOverrides = { 0 };
		MeshLaunchOverrides.pLocalRootArgumentsTableIndex = NULL;
		MeshLaunchOverrides.pProgramEntry = NULL;
		MeshLaunchOverrides.pNewName = &NodeID;
		MeshLaunchOverrides.pShareInputOf = NULL;
		MeshLaunchOverrides.pDispatchGrid = NULL;
		MeshLaunchOverrides.pMaxDispatchGrid = NULL;
		MeshLaunchOverrides.pMaxInputRecordsPerGraphEntryRecord = NULL;

		D3D12_NODE Node = { 0 };
		Node.NodeType = D3D12_NODE_TYPE_PROGRAM;
		Node.Program.Program = L"TriangleMeshNodeGenericProgram";
		Node.Program.OverridesType = D3D12_PROGRAM_NODE_OVERRIDES_TYPE_MESH_LAUNCH;
		Node.Program.pMeshLaunchOverrides = &MeshLaunchOverrides;

		D3D12_WORK_GRAPH_DESC WorkGraphDesc = { 0 };
		WorkGraphDesc.ProgramName = PROGRAM_NAME;
		WorkGraphDesc.Flags = D3D12_WORK_GRAPH_FLAG_INCLUDE_ALL_AVAILABLE_NODES;
		WorkGraphDesc.NumEntrypoints = 0;
		WorkGraphDesc.pEntrypoints = NULL;
		WorkGraphDesc.NumExplicitlyDefinedNodes = 1;
		WorkGraphDesc.pExplicitlyDefinedNodes = &Node;

		StateSubobjects[2].Type = D3D12_STATE_SUBOBJECT_TYPE_WORK_GRAPH;
		StateSubobjects[2].pDesc = &WorkGraphDesc;


		D3D12_DXIL_LIBRARY_DESC DxilLibraryDesc = { 0 };
		DxilLibraryDesc.DXILLibrary.pShaderBytecode = LibShaderFilePtr;
		DxilLibraryDesc.DXILLibrary.BytecodeLength = LibShaderFileSize;

		StateSubobjects[3].Type = D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY;
		StateSubobjects[3].pDesc = &DxilLibraryDesc;


		D3D12_DXIL_LIBRARY_DESC DxilLibraryDesc2 = { 0 };
		DxilLibraryDesc2.DXILLibrary.pShaderBytecode = PixelShaderFilePtr;
		DxilLibraryDesc2.DXILLibrary.BytecodeLength = PixelShaderFileSize;

		StateSubobjects[4].Type = D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY;
		StateSubobjects[4].pDesc = &DxilLibraryDesc2;


		D3D12_RASTERIZER_DESC2 RasterizerDesc = { 0 };
		RasterizerDesc.FillMode = D3D12_FILL_MODE_SOLID;
		RasterizerDesc.CullMode = D3D12_CULL_MODE_NONE;
		RasterizerDesc.FrontCounterClockwise = 1;
		RasterizerDesc.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
		RasterizerDesc.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
		RasterizerDesc.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
		RasterizerDesc.DepthClipEnable = TRUE;
		RasterizerDesc.LineRasterizationMode = D3D12_LINE_RASTERIZATION_MODE_ALIASED;
		RasterizerDesc.ForcedSampleCount = 0;
		RasterizerDesc.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;

		StateSubobjects[5].Type = D3D12_STATE_SUBOBJECT_TYPE_RASTERIZER;
		StateSubobjects[5].pDesc = &RasterizerDesc;


		struct D3D12_RT_FORMAT_ARRAY RtFormatArray = { 0 };
		RtFormatArray.RTFormats[0] = RTV_FORMAT;
		RtFormatArray.NumRenderTargets = 1;

		StateSubobjects[6].Type = D3D12_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS;
		StateSubobjects[6].pDesc = &RtFormatArray;


		LPCWSTR GenericProgramExports[] = { L"LineMeshShader", L"MeshNodePixelShader" };
		const D3D12_STATE_SUBOBJECT* GenericProgramSubobjects[] = { &StateSubobjects[5], &StateSubobjects[6] };

		D3D12_GENERIC_PROGRAM_DESC LineProgramSubobject = { 0 };
		LineProgramSubobject.ProgramName = NULL;
		LineProgramSubobject.NumExports = ARRAYSIZE(GenericProgramExports);
		LineProgramSubobject.pExports = GenericProgramExports;
		LineProgramSubobject.NumSubobjects = ARRAYSIZE(GenericProgramSubobjects);
		LineProgramSubobject.ppSubobjects = GenericProgramSubobjects;

		StateSubobjects[7].Type = D3D12_STATE_SUBOBJECT_TYPE_GENERIC_PROGRAM;
		StateSubobjects[7].pDesc = &LineProgramSubobject;


		LPCWSTR GenericProgramExports2[] = { L"TriangleMeshShader", L"MeshNodePixelShader" };
		const D3D12_STATE_SUBOBJECT* GenericProgramSubobjects2[] = { &StateSubobjects[5], &StateSubobjects[6] };

		D3D12_GENERIC_PROGRAM_DESC TriangleProgramSubobject = { 0 };
		TriangleProgramSubobject.ProgramName = L"TriangleMeshNodeGenericProgram";
		TriangleProgramSubobject.NumExports = ARRAYSIZE(GenericProgramExports2);
		TriangleProgramSubobject.pExports = GenericProgramExports2;
		TriangleProgramSubobject.NumSubobjects = ARRAYSIZE(GenericProgramSubobjects2);
		TriangleProgramSubobject.ppSubobjects = GenericProgramSubobjects2;

		StateSubobjects[8].Type = D3D12_STATE_SUBOBJECT_TYPE_GENERIC_PROGRAM;
		StateSubobjects[8].pDesc = &TriangleProgramSubobject;

		D3D12_STATE_OBJECT_DESC StateObjectDesc = { 0 };
		StateObjectDesc.Type = D3D12_STATE_OBJECT_TYPE_EXECUTABLE;
		StateObjectDesc.NumSubobjects = ARRAYSIZE(StateSubobjects);
		StateObjectDesc.pSubobjects = StateSubobjects;

		THROW_ON_FAIL(ID3D12Device10_CreateStateObject(Device, &StateObjectDesc, &IID_ID3D12StateObject, &StateObject));

		THROW_ON_FALSE(UnmapViewOfFile(LibShaderFilePtr));
		THROW_ON_FALSE(CloseHandle(LibShaderFileMap));
		THROW_ON_FALSE(CloseHandle(LibShaderFile));

		THROW_ON_FALSE(UnmapViewOfFile(PixelShaderFilePtr));
		THROW_ON_FALSE(CloseHandle(PixelShaderFileMap));
		THROW_ON_FALSE(CloseHandle(PixelShaderFile));
	}

	D3D12_WORK_GRAPH_MEMORY_REQUIREMENTS MemoryRequirements = { 0 };

	{
		ID3D12WorkGraphProperties1* WorkGraphProperties;
		THROW_ON_FAIL(ID3D12StateObject_QueryInterface(StateObject, &IID_ID3D12WorkGraphProperties1, &WorkGraphProperties));
		const UINT WorkGraphIndex = ID3D12WorkGraphProperties1_GetWorkGraphIndex(WorkGraphProperties, PROGRAM_NAME);
		ID3D12WorkGraphProperties1_SetMaximumInputRecords(WorkGraphProperties, WorkGraphIndex, 1, 1);
		ID3D12WorkGraphProperties1_GetWorkGraphMemoryRequirements(WorkGraphProperties, WorkGraphIndex, &MemoryRequirements);
		THROW_ON_FAIL(ID3D12WorkGraphProperties1_Release(WorkGraphProperties));
	}

	ID3D12Resource* BackingMemoryResource = NULL;

	if (MemoryRequirements.MaxSizeInBytes)
	{
		D3D12_HEAP_PROPERTIES HeapProperties = { 0 };
		HeapProperties.Type = D3D12_HEAP_TYPE_DEFAULT;
		HeapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
		HeapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

		D3D12_RESOURCE_DESC ResourceDesc = { 0 };
		ResourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		ResourceDesc.Alignment = 0;
		ResourceDesc.Width = MemoryRequirements.MaxSizeInBytes;
		ResourceDesc.Height = 1;
		ResourceDesc.DepthOrArraySize = 1;
		ResourceDesc.MipLevels = 1;
		ResourceDesc.Format = DXGI_FORMAT_UNKNOWN;
		ResourceDesc.SampleDesc.Count = 1;
		ResourceDesc.SampleDesc.Quality = 0;
		ResourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		ResourceDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

		THROW_ON_FAIL(ID3D12Device10_CreateCommittedResource3(
			Device,
			&HeapProperties,
			D3D12_HEAP_FLAG_NONE,
			&ResourceDesc,
			D3D12_BARRIER_LAYOUT_UNDEFINED,
			NULL,
			NULL,
			0,
			NULL,
			&IID_ID3D12Resource,
			&BackingMemoryResource));
	}

	DxObjects.SetProgramDesc.Type = D3D12_PROGRAM_TYPE_WORK_GRAPH;

	{
		ID3D12StateObjectProperties1* StateObjectProperties;
		THROW_ON_FAIL(ID3D12StateObject_QueryInterface(StateObject, &IID_ID3D12StateObjectProperties1, &StateObjectProperties));
		ID3D12StateObjectProperties1_GetProgramIdentifier(StateObjectProperties, &DxObjects.SetProgramDesc.WorkGraph.ProgramIdentifier, PROGRAM_NAME);
		THROW_ON_FAIL(ID3D12StateObjectProperties1_Release(StateObjectProperties));
	}

	DxObjects.SetProgramDesc.WorkGraph.Flags = D3D12_SET_WORK_GRAPH_FLAG_INITIALIZE;

	if (BackingMemoryResource)
	{
		DxObjects.SetProgramDesc.WorkGraph.BackingMemory.StartAddress = ID3D12Resource_GetGPUVirtualAddress(BackingMemoryResource);
		DxObjects.SetProgramDesc.WorkGraph.BackingMemory.SizeInBytes = MemoryRequirements.MaxSizeInBytes;
	}

	THROW_ON_FALSE(SetWindowLongPtrW(Window, GWLP_WNDPROC, (LONG_PTR)WndProc) != 0);

	DispatchMessageW(&(MSG) {
		.hwnd = Window,
		.message = WM_INIT,
		.wParam = (WPARAM)&DxObjects,
		.lParam = 0
	});


	DispatchMessageW(&(MSG) {
		.hwnd = Window,
		.message = WM_SIZE,
		.wParam = SIZE_RESTORED,
		.lParam = MAKELONG(WindowRect.right - WindowRect.left, WindowRect.bottom - WindowRect.top)
	});

	MSG Message = { 0 };

	while (Message.message != WM_QUIT)
	{
		if (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
		{
			TranslateMessage(&Message);
			DispatchMessageW(&Message);
		}
	}

	WaitForPreviousFrame(&DxObjects);

	THROW_ON_FAIL(ID3D12Resource_Release(BackingMemoryResource));
	THROW_ON_FAIL(ID3D12StateObject_Release(StateObject));

	THROW_ON_FAIL(IDXGISwapChain3_Release(DxObjects.SwapChain));

	for(int i = 0; i < BUFFER_COUNT; i++)
	{
		THROW_ON_FAIL(ID3D12Resource_Release(DxObjects.RenderTargets[i]));
	}

	THROW_ON_FAIL(ID3D12DescriptorHeap_Release(RenderViewDescriptorHeap));

	THROW_ON_FAIL(ID3D12CommandAllocator_Release(DxObjects.CommandAllocator));
	THROW_ON_FAIL(ID3D12CommandQueue_Release(DxObjects.CommandQueue));
	THROW_ON_FAIL(ID3D12GraphicsCommandList10_Release(DxObjects.CommandList));

	THROW_ON_FAIL(ID3D12RootSignature_Release(DxObjects.GlobalRootSignature));

	for (int i = 0; i < BUFFER_COUNT; i++)
	{
		THROW_ON_FAIL(ID3D12Fence_Release(DxObjects.Fence[i]));
	}

	THROW_ON_FALSE(CloseHandle(DxObjects.FenceEvent));


#ifdef _DEBUG
	THROW_ON_FAIL(ID3D12InfoQueue_Release(InfoQueue));
#endif

	THROW_ON_FAIL(ID3D12Device10_Release(Device));

#ifdef _DEBUG
	THROW_ON_FAIL(ID3D12Debug6_Release(DebugController));
#endif

	THROW_ON_FALSE(UnregisterClassW(WindowClass.lpszClassName, Instance));

	THROW_ON_FALSE(DestroyCursor(Cursor));
	THROW_ON_FALSE(DestroyIcon(Icon));

#ifdef _DEBUG
	{
		IDXGIDebug1* DxgiDebug;
		THROW_ON_FAIL(DXGIGetDebugInterface1(0, &IID_IDXGIDebug1, &DxgiDebug));
		THROW_ON_FAIL(IDXGIDebug1_ReportLiveObjects(DxgiDebug, DXGI_DEBUG_ALL, DXGI_DEBUG_RLO_SUMMARY | DXGI_DEBUG_RLO_IGNORE_INTERNAL));
	}
#endif

	return 0;
}

LRESULT CALLBACK PreInitProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
	switch (Message)
	{
	case WM_DESTROY:
		PostQuitMessage(0);
		break;
	default:
		return DefWindowProcW(Window, Message, wParam, lParam);
	}
	return 0;
}

LRESULT CALLBACK IdleProc(HWND Window, UINT message, WPARAM wParam, LPARAM lParam)
{
	switch (message)
	{
	case WM_PAINT:
		Sleep(25);
		break;
	case WM_SIZE:
		if (wParam == SIZE_RESTORED)
			THROW_ON_FALSE(SetWindowLongPtrW(Window, GWLP_WNDPROC, (LONG_PTR)WndProc) != 0);
		break;
	case WM_DESTROY:
		PostQuitMessage(0);
		break;
	default:
		return DefWindowProcW(Window, message, wParam, lParam);
	}
	return 0;
}

LRESULT CALLBACK WndProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
	static D3D12_VIEWPORT Viewport = { 0 };
	static D3D12_RECT ScissorRect = { 0 };

	static bool bFullScreen = false;
	static bool bVsync = true;

	static struct DxObjects* DxObjects;

	switch (Message)
	{
	case WM_INIT:
		Viewport.TopLeftX = 0;
		Viewport.TopLeftY = 0;
		Viewport.MinDepth = D3D12_MIN_DEPTH;
		Viewport.MaxDepth = D3D12_MAX_DEPTH;

		ScissorRect.left = 0;
		ScissorRect.top = 0;

		DxObjects = (struct DxObjects*)wParam;
		break;
	case WM_KEYDOWN:
		switch (wParam)
		{
		case VK_ESCAPE:
			THROW_ON_FALSE(DestroyWindow(Window));
			break;
		case 'V':
			if (!(lParam & 1 << 30))
				bVsync = !bVsync;
			break;
		}
		break;
	case WM_SYSKEYDOWN:
		if (wParam == VK_RETURN && (lParam & 0x60000000) == 0x20000000)
		{
			bFullScreen = !bFullScreen;

			if (bFullScreen)
			{
				THROW_ON_FALSE(SetWindowLongPtrW(Window, GWL_EXSTYLE, WS_EX_TOPMOST) != 0);
				THROW_ON_FALSE(SetWindowLongPtrW(Window, GWL_STYLE, 0) != 0);

				THROW_ON_FALSE(ShowWindow(Window, SW_SHOWMAXIMIZED));
			}
			else
			{
				THROW_ON_FALSE(SetWindowLongPtrW(Window, GWL_STYLE, WS_OVERLAPPEDWINDOW) != 0);
				THROW_ON_FALSE(SetWindowLongPtrW(Window, GWL_EXSTYLE, 0) != 0);

				THROW_ON_FALSE(ShowWindow(Window, SW_SHOWMAXIMIZED));
			}
		}
		break;
	case WM_SIZE:
		WaitForPreviousFrame(DxObjects);
		if (wParam == SIZE_MINIMIZED)
		{
			THROW_ON_FALSE(SetWindowLongPtrW(Window, GWLP_WNDPROC, (LONG_PTR)IdleProc) != 0);
			break;
		}

		Viewport.Width = LOWORD(lParam);
		Viewport.Height = HIWORD(lParam);

		ScissorRect.right = LOWORD(lParam);
		ScissorRect.bottom = HIWORD(lParam);

		if (DxObjects->RenderTargets[0])
		{
			for (int i = 0; i < BUFFER_COUNT; i++)
			{
				THROW_ON_FAIL(ID3D12Resource_Release(DxObjects->RenderTargets[i]));
				DxObjects->FenceValue[i] = DxObjects->FenceValue[DxObjects->FrameIndex] + 1;
			}
		}

		THROW_ON_FAIL(IDXGISwapChain3_ResizeBuffers(DxObjects->SwapChain, BUFFER_COUNT, LOWORD(lParam), HIWORD(lParam), RTV_FORMAT, DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING));

		DxObjects->FrameIndex = IDXGISwapChain3_GetCurrentBackBufferIndex(DxObjects->SwapChain);

		{
			D3D12_CPU_DESCRIPTOR_HANDLE RtvHandle = DxObjects->RtvHandle;

			for (int i = 0; i < BUFFER_COUNT; i++)
			{
				THROW_ON_FAIL(IDXGISwapChain3_GetBuffer(DxObjects->SwapChain, i, &IID_ID3D12Resource, &DxObjects->RenderTargets[i]));
				ID3D12Device10_CreateRenderTargetView(Device, DxObjects->RenderTargets[i], NULL, RtvHandle);
				RtvHandle.ptr += DxObjects->RtvDescriptorSize;
			}
		}

		break;
	case WM_PAINT:
	{
		WaitForPreviousFrame(DxObjects);
		THROW_ON_FAIL(ID3D12CommandAllocator_Reset(DxObjects->CommandAllocator));

		THROW_ON_FAIL(ID3D12GraphicsCommandList10_Reset(DxObjects->CommandList, DxObjects->CommandAllocator, NULL));

		{
			D3D12_TEXTURE_BARRIER TextureBarrier = { 0 };
			TextureBarrier.SyncBefore = D3D12_BARRIER_SYNC_ALL;
			TextureBarrier.SyncAfter = D3D12_BARRIER_SYNC_RENDER_TARGET;
			TextureBarrier.AccessBefore = D3D12_BARRIER_ACCESS_COMMON;
			TextureBarrier.AccessAfter = D3D12_BARRIER_ACCESS_RENDER_TARGET;
			TextureBarrier.LayoutBefore = D3D12_BARRIER_LAYOUT_PRESENT;
			TextureBarrier.LayoutAfter = D3D12_BARRIER_LAYOUT_RENDER_TARGET;
			TextureBarrier.pResource = DxObjects->RenderTargets[DxObjects->FrameIndex];
			TextureBarrier.Flags = D3D12_TEXTURE_BARRIER_FLAG_NONE;

			D3D12_BARRIER_GROUP ResourceBarrier = { 0 };
			ResourceBarrier.Type = D3D12_BARRIER_TYPE_TEXTURE;
			ResourceBarrier.NumBarriers = 1;
			ResourceBarrier.pTextureBarriers = &TextureBarrier;
			ID3D12GraphicsCommandList7_Barrier(DxObjects->CommandList, 1, &ResourceBarrier);
		}

		ID3D12GraphicsCommandList10_RSSetViewports(DxObjects->CommandList, 1, &Viewport);

		ID3D12GraphicsCommandList10_RSSetScissorRects(DxObjects->CommandList, 1, &ScissorRect);

		D3D12_CPU_DESCRIPTOR_HANDLE RtvHandle;
		RtvHandle.ptr = DxObjects->RtvHandle.ptr + DxObjects->FrameIndex * DxObjects->RtvDescriptorSize;

		ID3D12GraphicsCommandList10_ClearRenderTargetView(DxObjects->CommandList, RtvHandle, ((float[4]) { 1, 1, 1, 1 }), 0, NULL);

		ID3D12GraphicsCommandList10_OMSetRenderTargets(DxObjects->CommandList, 1, &RtvHandle, FALSE, NULL);

		ID3D12GraphicsCommandList10_SetGraphicsRootSignature(DxObjects->CommandList, DxObjects->GlobalRootSignature);
		ID3D12GraphicsCommandList10_SetProgram(DxObjects->CommandList, &DxObjects->SetProgramDesc);

		{
			D3D12_DISPATCH_GRAPH_DESC DispatchGraphDesc = { 0 };
			DispatchGraphDesc.Mode = D3D12_DISPATCH_MODE_NODE_CPU_INPUT;
			DispatchGraphDesc.NodeCPUInput.EntrypointIndex = 0;
			DispatchGraphDesc.NodeCPUInput.NumRecords = 1;
			DispatchGraphDesc.NodeCPUInput.pRecords = NULL;
			DispatchGraphDesc.NodeCPUInput.RecordStrideInBytes = 0;
			ID3D12GraphicsCommandList10_DispatchGraph(DxObjects->CommandList, &DispatchGraphDesc);
		}

		{
			D3D12_TEXTURE_BARRIER TextureBarrier = { 0 };
			TextureBarrier.SyncBefore = D3D12_BARRIER_SYNC_RENDER_TARGET;
			TextureBarrier.SyncAfter = D3D12_BARRIER_SYNC_ALL;
			TextureBarrier.AccessBefore = D3D12_BARRIER_ACCESS_RENDER_TARGET;
			TextureBarrier.AccessAfter = D3D12_BARRIER_ACCESS_COMMON;
			TextureBarrier.LayoutBefore = D3D12_BARRIER_LAYOUT_RENDER_TARGET;
			TextureBarrier.LayoutAfter = D3D12_BARRIER_LAYOUT_PRESENT;
			TextureBarrier.pResource = DxObjects->RenderTargets[DxObjects->FrameIndex];
			TextureBarrier.Flags = D3D12_TEXTURE_BARRIER_FLAG_NONE;

			D3D12_BARRIER_GROUP ResourceBarrier = { 0 };
			ResourceBarrier.Type = D3D12_BARRIER_TYPE_TEXTURE;
			ResourceBarrier.NumBarriers = 1;
			ResourceBarrier.pTextureBarriers = &TextureBarrier;
			ID3D12GraphicsCommandList7_Barrier(DxObjects->CommandList, 1, &ResourceBarrier);
		}

		DxObjects->SetProgramDesc.WorkGraph.Flags = D3D12_SET_WORK_GRAPH_FLAG_NONE;

		THROW_ON_FAIL(ID3D12GraphicsCommandList10_Close(DxObjects->CommandList));

		ID3D12CommandQueue_ExecuteCommandLists(DxObjects->CommandQueue, 1, &DxObjects->CommandList);

		THROW_ON_FAIL(IDXGISwapChain3_Present(DxObjects->SwapChain, bVsync ? 1 : 0, bVsync ? 0 : DXGI_PRESENT_ALLOW_TEARING));
		break;
	}
	case WM_DESTROY:
		PostQuitMessage(0);
		break;
	default:
		return DefWindowProcW(Window, Message, wParam, lParam);
	}
	return 0;
}

inline void WaitForPreviousFrame(struct DxObjects* restrict DxObjects)
{
	DxObjects->FrameIndex = IDXGISwapChain3_GetCurrentBackBufferIndex(DxObjects->SwapChain);
	THROW_ON_FAIL(ID3D12CommandQueue_Signal(DxObjects->CommandQueue, DxObjects->Fence[DxObjects->FrameIndex], ++DxObjects->FenceValue[DxObjects->FrameIndex]));

	if (ID3D12Fence_GetCompletedValue(DxObjects->Fence[DxObjects->FrameIndex]) < DxObjects->FenceValue[DxObjects->FrameIndex])
	{
		THROW_ON_FAIL(ID3D12Fence_SetEventOnCompletion(DxObjects->Fence[DxObjects->FrameIndex], DxObjects->FenceValue[DxObjects->FrameIndex], DxObjects->FenceEvent));
		THROW_ON_FALSE(WaitForSingleObject(DxObjects->FenceEvent, INFINITE) == WAIT_OBJECT_0);
	}
}
