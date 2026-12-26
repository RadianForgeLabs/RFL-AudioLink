#include "rfl/win/device_enumerator.hpp"
#include "rfl/win/com_scope.hpp"

#include <Windows.h>
#include <objbase.h>
#include <initguid.h>
#include <propsys.h>
#include <audioclient.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <cwctype>
#include <unordered_map>
#include <unordered_set>

namespace rfl::win {

namespace {

// {104EA319-6EE2-4701-BD47-8DDBF425BBE5}, 2 — DEVPKEY_Bluetooth_Battery (PnP battery percent 0..100)
constexpr DEVPROPKEY kDevPkeyBluetoothBattery = {
    {0x104EA319, 0x6EE2, 0x4701, {0xBD, 0x47, 0x8D, 0xDB, 0xF4, 0x25, 0xBB, 0xE5}},
    2
};

// {2BD67D8B-8BEB-48D5-87E0-6CDA3428040A}, 1 — DEVPKEY_Bluetooth_DeviceAddress
constexpr DEVPROPKEY kDevPkeyBluetoothAddress = {
    {0x2BD67D8B, 0x8BEB, 0x48D5, {0x87, 0xE0, 0x6C, 0xDA, 0x34, 0x28, 0x04, 0x0A}},
    1
};

// {83DA6326-97A6-4088-9453-A1923F573B29}, 3 — DEVPKEY_Device_ContainerId
constexpr DEVPROPKEY kDevPkeyContainerId = {
    {0x8C7ED206, 0x3F8A, 0x4827, {0xB3, 0xAB, 0xAE, 0x9E, 0x1F, 0xAE, 0xFC, 0x6C}},
    2
};

std::wstring to_lower_copy(std::wstring_view sv) {
    std::wstring out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return out;
}

std::wstring get_store_string(IPropertyStore* store, const PROPERTYKEY& key) {
    if (store == nullptr) {
        return {};
    }
    PropVariantScope pv;
    if (SUCCEEDED(store->GetValue(key, &pv)) && pv.ref().vt == VT_LPWSTR && pv.ref().pwszVal != nullptr) {
        return std::wstring(pv.ref().pwszVal);
    }
    return {};
}

bool get_devnode_string(DEVINST devinst, const DEVPROPKEY& key, std::wstring& out) {
    DEVPROPTYPE type = 0;
    ULONG size = 0;
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devinst, &key, &type, nullptr, &size, 0);
    if (cr != CR_BUFFER_SMALL || (type != DEVPROP_TYPE_STRING && type != DEVPROP_TYPE_GUID)) {
        return false;
    }
    if (type == DEVPROP_TYPE_GUID && size == sizeof(GUID)) {
        GUID g{};
        if (CM_Get_DevNode_PropertyW(devinst, &key, &type, reinterpret_cast<PBYTE>(&g), &size, 0) == CR_SUCCESS) {
            wchar_t buf[64]{};
            StringFromGUID2(g, buf, static_cast<int>(std::size(buf)));
            out.assign(buf);
            return true;
        }
        return false;
    }
    std::wstring buf(size / sizeof(wchar_t), L'\0');
    if (CM_Get_DevNode_PropertyW(devinst, &key, &type, reinterpret_cast<PBYTE>(buf.data()), &size, 0) == CR_SUCCESS) {
        while (!buf.empty() && buf.back() == L'\0') {
            buf.pop_back();
        }
        out = std::move(buf);
        return true;
    }
    return false;
}

bool get_devnode_battery(DEVINST devinst, int32_t& percent_out) {
    DEVPROPTYPE type = 0;
    ULONG size = 0;
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devinst, &kDevPkeyBluetoothBattery, &type, nullptr, &size, 0);
    if (cr != CR_BUFFER_SMALL || size == 0) {
        return false;
    }
    std::vector<BYTE> data(size);
    if (CM_Get_DevNode_PropertyW(devinst, &kDevPkeyBluetoothBattery, &type, data.data(), &size, 0) != CR_SUCCESS) {
        return false;
    }
    if (type == DEVPROP_TYPE_BYTE && size >= 1) {
        const int32_t v = static_cast<int32_t>(data[0]);
        if (v >= 0 && v <= 100) {
            percent_out = v;
            return true;
        }
    } else if ((type == DEVPROP_TYPE_UINT32 || type == DEVPROP_TYPE_INT32) && size >= 4) {
        int32_t v = 0;
        std::memcpy(&v, data.data(), sizeof(v));
        if (v >= 0 && v <= 100) {
            percent_out = v;
            return true;
        }
    }
    return false;
}

std::wstring guid_to_wstring(const GUID& g) {
    wchar_t buf[64]{};
    StringFromGUID2(g, buf, static_cast<int>(std::size(buf)));
    return std::wstring(buf);
}

bool get_devnode_guid(DEVINST devinst, const DEVPROPKEY& key, GUID& out) {
    DEVPROPTYPE type = 0;
    ULONG size = sizeof(GUID);
    return CM_Get_DevNode_PropertyW(devinst, &key, &type, reinterpret_cast<PBYTE>(&out), &size, 0) == CR_SUCCESS
        && type == DEVPROP_TYPE_GUID;
}

bool is_zero_or_base_container_guid(const GUID& g) {
    // {00000000-0000-0000-ffff-ffffffffffff} is Windows' base internal PC container.
    constexpr GUID kBaseContainer = {0x00000000, 0x0000, 0x0000, {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
    return IsEqualGUID(g, GUID_NULL) != FALSE || IsEqualGUID(g, kBaseContainer) != FALSE;
}

std::wstring extract_mac_from_string(const std::wstring& s) {
    // Look for "dev_XXXXXXXXXXXX" or 12 hex digits inside a BTHENUM/BTHLE instance ID.
    const std::wstring low = to_lower_copy(s);
    const size_t pos = low.find(L"dev_");
    if (pos != std::wstring::npos && pos + 16 <= low.size()) {
        std::wstring mac = low.substr(pos + 4, 12);
        bool all_hex = std::all_of(mac.begin(), mac.end(), [](wchar_t c) { return std::iswxdigit(c) != 0; });
        if (all_hex) {
            std::transform(mac.begin(), mac.end(), mac.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
            return mac;
        }
    }
    return {};
}

std::string normalize_guid_key(const std::wstring& g) {
    return wide_to_utf8(to_lower_copy(g));
}

struct ContainerNodeInfo {
    int32_t battery_percent = -1;
    std::wstring bt_address;
    bool has_bthle = false;
    bool has_a2dp = false;
    bool has_hfp = false;
    bool has_bt = false;
};

// Build one fast lookup table of present PnP devnodes grouped by ContainerId so we can
// reliably associate AudioEndpoint SWD\MMDEVAPI nodes with their Bluetooth parent/siblings
// (where DEVPKEY_Bluetooth_Battery and DEVPKEY_Bluetooth_DeviceAddress live).
std::unordered_map<std::string, ContainerNodeInfo> scan_present_bt_containers() {
    std::unordered_map<std::string, ContainerNodeInfo> map;

    ULONG list_len = 0;
    if (CM_Get_Device_ID_List_SizeW(&list_len, nullptr, CM_GETIDLIST_FILTER_PRESENT) != CR_SUCCESS || list_len == 0) {
        return map;
    }
    std::vector<wchar_t> multi_sz(list_len, L'\0');
    if (CM_Get_Device_ID_ListW(nullptr, multi_sz.data(), list_len, CM_GETIDLIST_FILTER_PRESENT) != CR_SUCCESS) {
        return map;
    }

    for (const wchar_t* cur = multi_sz.data(); *cur != L'\0'; cur += std::wcslen(cur) + 1) {
        const std::wstring low_id = to_lower_copy(cur);
        const bool looks_bt = low_id.rfind(L"bthenum\\", 0) == 0 ||
                              low_id.rfind(L"bthhfenum\\", 0) == 0 ||
                              low_id.rfind(L"bthle\\", 0) == 0 ||
                              low_id.rfind(L"bthledevice\\", 0) == 0;
        if (!looks_bt) {
            continue;
        }

        DEVINST devinst = 0;
        if (CM_Locate_DevNodeW(&devinst, const_cast<DEVINSTID_W>(cur), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) {
            continue;
        }

        GUID container_id{};
        if (!get_devnode_guid(devinst, kDevPkeyContainerId, container_id) || is_zero_or_base_container_guid(container_id)) {
            continue;
        }

        auto& info = map[normalize_guid_key(guid_to_wstring(container_id))];
        info.has_bt = true;

        if (low_id.rfind(L"bthle", 0) == 0) {
            info.has_bthle = true;
        }
        if (low_id.find(L"0000110b") != std::wstring::npos || low_id.find(L"0000110a") != std::wstring::npos) {
            info.has_a2dp = true;
        }
        if (low_id.rfind(L"bthhfenum\\", 0) == 0) {
            info.has_hfp = true;
        }

        int32_t batt = -1;
        if (info.battery_percent < 0 && get_devnode_battery(devinst, batt)) {
            info.battery_percent = batt;
        }

        if (info.bt_address.empty()) {
            std::wstring addr;
            if (get_devnode_string(devinst, kDevPkeyBluetoothAddress, addr) && !addr.empty()) {
                info.bt_address = std::move(addr);
            } else {
                info.bt_address = extract_mac_from_string(cur);
            }
        }
    }

    return map;
}

rfl::audio::TransportType classify_transport(
    const rfl::audio::DeviceEndpointInfo& info,
    const ContainerNodeInfo* container) {
    const std::wstring enum_low = to_lower_copy(info.enumerator_name);
    const std::wstring iface_low = to_lower_copy(info.interface_name);
    const std::wstring pnp_low = to_lower_copy(info.pnp_instance_id);
    const std::wstring name_low = to_lower_copy(info.friendly_name);
    const std::wstring desc_low = to_lower_copy(info.description);

    if (iface_low.find(L"virtual") != std::wstring::npos ||
        desc_low.find(L"vb-audio") != std::wstring::npos ||
        desc_low.find(L"virtual audio") != std::wstring::npos ||
        desc_low.find(L"rfl audiolink") != std::wstring::npos ||
        name_low.find(L"rfl audiolink") != std::wstring::npos ||
        pnp_low.find(L"rflaudiolink") != std::wstring::npos ||
        pnp_low.rfind(L"root\\media\\", 0) == 0) {
        return rfl::audio::TransportType::Virtual;
    }

    if (enum_low == L"bthle" || enum_low == L"bthledevice" ||
        pnp_low.find(L"bthle") != std::wstring::npos ||
        desc_low.find(L"le audio") != std::wstring::npos ||
        iface_low.find(L"le audio") != std::wstring::npos) {
        return rfl::audio::TransportType::BluetoothLeAudio;
    }

    if (enum_low == L"bthhfenum" || pnp_low.find(L"bthhfenum") != std::wstring::npos ||
        name_low.find(L"hands-free") != std::wstring::npos ||
        desc_low.find(L"hands-free") != std::wstring::npos ||
        iface_low.find(L"hands-free") != std::wstring::npos) {
        return rfl::audio::TransportType::BluetoothHandsFree;
    }

    if (enum_low == L"bthenum" || pnp_low.find(L"bthenum") != std::wstring::npos ||
        pnp_low.find(L"0000110b") != std::wstring::npos ||
        desc_low.find(L"bluetooth") != std::wstring::npos ||
        iface_low.find(L"bluetooth") != std::wstring::npos) {
        if (container != nullptr && container->has_bthle && !container->has_a2dp) {
            return rfl::audio::TransportType::BluetoothLeAudio;
        }
        return rfl::audio::TransportType::BluetoothClassicA2dp;
    }

    if (enum_low == L"usb" || pnp_low.rfind(L"usb\\", 0) == 0 ||
        iface_low.find(L"usb audio") != std::wstring::npos) {
        return rfl::audio::TransportType::UsbAudio;
    }

    if (enum_low == L"hdaudio" || enum_low == L"intelaudio" ||
        iface_low.find(L"realtek") != std::wstring::npos ||
        iface_low.find(L"high definition audio") != std::wstring::npos ||
        desc_low.find(L"speaker") != std::wstring::npos) {
        return rfl::audio::TransportType::WiredOrIntegrated;
    }

    if (container != nullptr && container->has_bt) {
        if (container->has_bthle && !container->has_a2dp) {
            return rfl::audio::TransportType::BluetoothLeAudio;
        }
        return rfl::audio::TransportType::BluetoothClassicA2dp;
    }

    return rfl::audio::TransportType::Unknown;
}

void populate_device_info(
    IMMDevice* device,
    const std::unordered_map<std::string, ContainerNodeInfo>& bt_containers,
    const std::wstring& def_console,
    const std::wstring& def_media,
    const std::wstring& def_comms,
    bool probe_client3,
    rfl::audio::DeviceEndpointInfo& info) {
    info = {};

    CoTaskMemScope<wchar_t> id_ptr;
    if (SUCCEEDED(device->GetId(id_ptr.put())) && id_ptr) {
        info.id = id_ptr.get();
    }

    DWORD state = 0;
    if (SUCCEEDED(device->GetState(&state))) {
        info.is_active = (state == DEVICE_STATE_ACTIVE);
    }

    info.is_default_console = (!def_console.empty() && _wcsicmp(info.id.c_str(), def_console.c_str()) == 0);
    info.is_default_multimedia = (!def_media.empty() && _wcsicmp(info.id.c_str(), def_media.c_str()) == 0);
    info.is_default_communications = (!def_comms.empty() && _wcsicmp(info.id.c_str(), def_comms.c_str()) == 0);

    ComPtr<IPropertyStore> store;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) && store) {
        info.friendly_name = get_store_string(store.Get(), PKEY_Device_FriendlyName);
        info.description = get_store_string(store.Get(), PKEY_Device_DeviceDesc);
        info.interface_name = get_store_string(store.Get(), PKEY_DeviceInterface_FriendlyName);
        info.enumerator_name = get_store_string(store.Get(), PKEY_Device_EnumeratorName);
        info.pnp_instance_id = get_store_string(store.Get(), PKEY_Device_InstanceId);
        if (info.friendly_name.empty()) {
            info.friendly_name = info.description;
        }
    }

    const ContainerNodeInfo* container_match = nullptr;

    // Look up the SWD endpoint's container ID and parent device metadata.
    if (!info.pnp_instance_id.empty()) {
        DEVINST devinst = 0;
        if (CM_Locate_DevNodeW(&devinst, const_cast<DEVINSTID_W>(info.pnp_instance_id.c_str()), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS) {
            GUID cid{};
            if (get_devnode_guid(devinst, kDevPkeyContainerId, cid) && !is_zero_or_base_container_guid(cid)) {
                auto it = bt_containers.find(normalize_guid_key(guid_to_wstring(cid)));
                if (it != bt_containers.end()) {
                    container_match = &it->second;
                }
            }
            // Fallback: inspect parent devnode enumerator / battery / BT address directly.
            DEVINST parent = 0;
            if (CM_Get_Parent(&parent, devinst, 0) == CR_SUCCESS) {
                std::wstring parent_enum;
                if (info.enumerator_name.empty() && get_devnode_string(parent, DEVPKEY_Device_EnumeratorName, parent_enum)) {
                    info.enumerator_name = parent_enum;
                }
                int32_t batt = -1;
                if (get_devnode_battery(parent, batt)) {
                    info.battery_percent = batt;
                }
                std::wstring addr;
                if (get_devnode_string(parent, kDevPkeyBluetoothAddress, addr) && !addr.empty()) {
                    info.bluetooth_address = addr;
                }
            }
        }
    }

    // Also try matching endpoint instance ID / SWD ID to a container GUID or device name.
    if (container_match != nullptr) {
        if (info.battery_percent < 0 && container_match->battery_percent >= 0) {
            info.battery_percent = container_match->battery_percent;
        }
        if (info.bluetooth_address.empty() && !container_match->bt_address.empty()) {
            info.bluetooth_address = container_match->bt_address;
        }
    }

    // Fallback: inspect enumerator directly from PKEY_Device_InstanceId / store.
    if (info.pnp_instance_id.empty()) {
        // Derive SWD\MMDEVAPI\{...} instance ID from MMDevice ID if property store omitted it.
        if (info.id.rfind(L"{", 0) == 0) {
            info.pnp_instance_id = L"SWD\\MMDEVAPI\\" + info.id;
        }
    }

    // Try matching via container_id stored on IMMDevice IPropertyStore as PKEY_Device_ContainerId.
    if (container_match == nullptr && store) {
        PropVariantScope pv;
        PROPERTYKEY pkey_container{};
        pkey_container.fmtid = kDevPkeyContainerId.fmtid;
        pkey_container.pid = kDevPkeyContainerId.pid;
        if (SUCCEEDED(store->GetValue(pkey_container, &pv)) && pv.ref().vt == VT_CLSID && pv.ref().puuid != nullptr) {
            auto it = bt_containers.find(normalize_guid_key(guid_to_wstring(*pv.ref().puuid)));
            if (it != bt_containers.end()) {
                container_match = &it->second;
                if (info.battery_percent < 0 && container_match->battery_percent >= 0) {
                    info.battery_percent = container_match->battery_percent;
                }
                if (info.bluetooth_address.empty() && !container_match->bt_address.empty()) {
                    info.bluetooth_address = container_match->bt_address;
                }
            }
        }
    }

    info.transport = classify_transport(info, container_match);
    info.is_bluetooth = (info.transport == rfl::audio::TransportType::BluetoothClassicA2dp ||
                         info.transport == rfl::audio::TransportType::BluetoothHandsFree ||
                         info.transport == rfl::audio::TransportType::BluetoothLeAudio);

    if (info.is_active) {
        ComPtr<IAudioClient> client;
        if (SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(client.GetAddressOf()))) && client) {
            CoTaskMemScope<WAVEFORMATEX> wfx;
            if (SUCCEEDED(client->GetMixFormat(wfx.put())) && wfx) {
                info.mix_format = parse_wave_format(wfx.get());

                if (probe_client3) {
                    ComPtr<IAudioClient3> client3;
                    if (SUCCEEDED(client.As(&client3)) && client3) {
                        UINT32 def_p = 0, fund_p = 0, min_p = 0, max_p = 0;
                        if (SUCCEEDED(client3->GetSharedModeEnginePeriod(wfx.get(), &def_p, &fund_p, &min_p, &max_p))) {
                            info.supports_audio_client3 = true;
                            info.default_period_frames = def_p;
                            info.fundamental_period_frames = fund_p;
                            info.min_period_frames = min_p;
                            info.max_period_frames = max_p;
                        }
                    }
                }
            }
        }
    }
}

std::wstring get_default_id(IMMDeviceEnumerator* enumerator, ERole role) {
    if (enumerator == nullptr) {
        return {};
    }
    ComPtr<IMMDevice> dev;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, role, &dev)) || !dev) {
        return {};
    }
    CoTaskMemScope<wchar_t> id_ptr;
    if (FAILED(dev->GetId(id_ptr.put())) || !id_ptr) {
        return {};
    }
    return std::wstring(id_ptr.get());
}

} // namespace

class DeviceEnumerator::NotificationClient final : public IMMNotificationClient {
public:
    explicit NotificationClient(DeviceChangeCallback cb) : callback_(std::move(cb)) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(ref_count_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const LONG count = ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (count == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(count);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) {
            return E_POINTER;
        }
        if (IsEqualIID(riid, __uuidof(IUnknown)) || IsEqualIID(riid, __uuidof(IMMNotificationClient))) {
            *ppv = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR pwstrDeviceId, DWORD dwNewState) override {
        dispatch({DeviceChangeKind::StateChanged, pwstrDeviceId ? pwstrDeviceId : L"", dwNewState, -1});
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR pwstrDeviceId) override {
        dispatch({DeviceChangeKind::Added, pwstrDeviceId ? pwstrDeviceId : L"", 0, -1});
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR pwstrDeviceId) override {
        dispatch({DeviceChangeKind::Removed, pwstrDeviceId ? pwstrDeviceId : L"", 0, -1});
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR pwstrDefaultDeviceId) override {
        if (flow == eRender) {
            dispatch({DeviceChangeKind::DefaultChanged, pwstrDefaultDeviceId ? pwstrDefaultDeviceId : L"", 0, static_cast<int32_t>(role)});
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR pwstrDeviceId, const PROPERTYKEY /*key*/) override {
        dispatch({DeviceChangeKind::PropertyChanged, pwstrDeviceId ? pwstrDeviceId : L"", 0, -1});
        return S_OK;
    }

    void detach() {
        std::lock_guard<std::mutex> lock(cb_mutex_);
        callback_ = nullptr;
    }

private:
    void dispatch(const DeviceChangeEvent& ev) {
        DeviceChangeCallback copy;
        {
            std::lock_guard<std::mutex> lock(cb_mutex_);
            copy = callback_;
        }
        if (copy) {
            copy(ev);
        }
    }

    std::atomic<LONG> ref_count_{1};
    std::mutex cb_mutex_;
    DeviceChangeCallback callback_;
};

DeviceEnumerator::DeviceEnumerator() = default;

DeviceEnumerator::~DeviceEnumerator() {
    stop_monitoring();
}

std::vector<rfl::audio::DeviceEndpointInfo> DeviceEnumerator::enumerate_render_endpoints(bool active_only, bool probe_client3) const {
    ComInitScope com;
    std::vector<rfl::audio::DeviceEndpointInfo> result;
    if (!com.ok()) {
        return result;
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return result;
    }

    const std::wstring def_console = get_default_id(enumerator.Get(), eConsole);
    const std::wstring def_media = get_default_id(enumerator.Get(), eMultimedia);
    const std::wstring def_comms = get_default_id(enumerator.Get(), eCommunications);
    const auto bt_containers = scan_present_bt_containers();

    const DWORD state_mask = active_only ? DEVICE_STATE_ACTIVE : DEVICE_STATEMASK_ALL;
    ComPtr<IMMDeviceCollection> collection;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, state_mask, &collection)) || !collection) {
        return result;
    }

    UINT count = 0;
    if (FAILED(collection->GetCount(&count))) {
        return result;
    }

    result.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        if (SUCCEEDED(collection->Item(i, &device)) && device) {
            rfl::audio::DeviceEndpointInfo info;
            populate_device_info(device.Get(), bt_containers, def_console, def_media, def_comms, probe_client3, info);
            if (!info.id.empty()) {
                result.push_back(std::move(info));
            }
        }
    }

    // Sort: active first, Bluetooth A2DP/LE Audio next, default first within group, then friendly name.
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        if (a.is_active != b.is_active) return a.is_active > b.is_active;
        const bool a_bt_music = (a.transport == rfl::audio::TransportType::BluetoothClassicA2dp || a.transport == rfl::audio::TransportType::BluetoothLeAudio);
        const bool b_bt_music = (b.transport == rfl::audio::TransportType::BluetoothClassicA2dp || b.transport == rfl::audio::TransportType::BluetoothLeAudio);
        if (a_bt_music != b_bt_music) return a_bt_music > b_bt_music;
        if (a.is_bluetooth != b.is_bluetooth) return a.is_bluetooth > b.is_bluetooth;
        return a.friendly_name < b.friendly_name;
    });

    return result;
}

std::wstring DeviceEnumerator::get_default_render_endpoint_id() const {
    ComInitScope com;
    if (!com.ok()) {
        return {};
    }
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return {};
    }
    std::wstring id = get_default_id(enumerator.Get(), eMultimedia);
    if (id.empty()) {
        id = get_default_id(enumerator.Get(), eConsole);
    }
    return id;
}

bool DeviceEnumerator::get_endpoint_info(const std::wstring& endpoint_id, rfl::audio::DeviceEndpointInfo& out, bool probe_client3) const {
    if (endpoint_id.empty()) {
        return false;
    }
    ComInitScope com;
    if (!com.ok()) {
        return false;
    }
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return false;
    }
    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDevice(endpoint_id.c_str(), &device)) || !device) {
        return false;
    }
    const std::wstring def_console = get_default_id(enumerator.Get(), eConsole);
    const std::wstring def_media = get_default_id(enumerator.Get(), eMultimedia);
    const std::wstring def_comms = get_default_id(enumerator.Get(), eCommunications);
    const auto bt_containers = scan_present_bt_containers();
    populate_device_info(device.Get(), bt_containers, def_console, def_media, def_comms, probe_client3, out);
    return !out.id.empty();
}

bool DeviceEnumerator::start_monitoring(DeviceChangeCallback callback) {
    stop_monitoring();
    std::lock_guard<std::mutex> lock(monitor_mutex_);

    ComInitScope com;
    if (!com.ok()) {
        return false;
    }

    IMMDeviceEnumerator* enumerator = nullptr;
    const HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
    if (FAILED(hr) || enumerator == nullptr) {
        return false;
    }

    auto* client = new NotificationClient(std::move(callback));
    const HRESULT reg_hr = enumerator->RegisterEndpointNotificationCallback(client);
    if (FAILED(reg_hr)) {
        client->Release();
        enumerator->Release();
        return false;
    }

    enumerator_raw_ = enumerator;
    notification_client_ = client;
    return true;
}

void DeviceEnumerator::stop_monitoring() {
    std::lock_guard<std::mutex> lock(monitor_mutex_);
    if (enumerator_raw_ != nullptr && notification_client_ != nullptr) {
        auto* enumerator = static_cast<IMMDeviceEnumerator*>(enumerator_raw_);
        notification_client_->detach();
        enumerator->UnregisterEndpointNotificationCallback(notification_client_);
        notification_client_->Release();
        enumerator->Release();
    }
    notification_client_ = nullptr;
    enumerator_raw_ = nullptr;
}

} // namespace rfl::win
