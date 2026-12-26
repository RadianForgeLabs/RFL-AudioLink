using Microsoft.Data.Sqlite;
using RFL.AudioLink.Contracts.Models;

namespace RFL.AudioLink.Contracts.Storage;

public sealed class SettingsRepository
{
    private readonly string _connectionString;
    private readonly string _dbPath;

    public SettingsRepository(string? dbPath = null)
    {
        if (string.IsNullOrWhiteSpace(dbPath))
        {
            string root = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "RadianForgeLabs",
                "RFLAudioLink");
            Directory.CreateDirectory(root);
            _dbPath = Path.Combine(root, "settings.db");
        }
        else
        {
            string? dir = Path.GetDirectoryName(Path.GetFullPath(dbPath));
            if (!string.IsNullOrEmpty(dir))
            {
                Directory.CreateDirectory(dir);
            }
            _dbPath = dbPath;
        }

        _connectionString = new SqliteConnectionStringBuilder
        {
            DataSource = _dbPath,
            Mode = SqliteOpenMode.ReadWriteCreate,
            Pooling = false
        }.ToString();
    }

    public string DatabasePath => _dbPath;

    public void Initialize()
    {
        using var conn = Open();
        using var cmd = conn.CreateCommand();
        cmd.CommandText = """
            CREATE TABLE IF NOT EXISTS app_settings (
                key TEXT PRIMARY KEY,
                value TEXT NOT NULL
            );

            CREATE TABLE IF NOT EXISTS output_profiles (
                endpoint_id TEXT PRIMARY KEY,
                display_name TEXT NOT NULL,
                selected INTEGER NOT NULL DEFAULT 0,
                volume REAL NOT NULL DEFAULT 1.0,
                is_muted INTEGER NOT NULL DEFAULT 0,
                manual_delay_ms REAL NOT NULL DEFAULT 0.0,
                updated_utc TEXT NOT NULL
            );
            """;
        cmd.ExecuteNonQuery();
    }

    public AppSettings LoadSettings()
    {
        var settings = new AppSettings();
        using var conn = Open();
        using var cmd = conn.CreateCommand();
        cmd.CommandText = "SELECT key, value FROM app_settings;";
        using var reader = cmd.ExecuteReader();
        while (reader.Read())
        {
            string key = reader.GetString(0);
            string value = reader.GetString(1);
            switch (key)
            {
                case "ThemeMode": settings.ThemeMode = value; break;
                case "EngineMode": settings.EngineMode = value; break;
                case "TargetBufferMs":
                    if (double.TryParse(value, System.Globalization.CultureInfo.InvariantCulture, out double ms))
                    {
                        settings.TargetBufferMs = Math.Clamp(ms, 20.0, 250.0);
                    }
                    break;
                case "EnableDriftCompensation":
                    if (bool.TryParse(value, out bool drift)) settings.EnableDriftCompensation = drift;
                    break;
                case "MinimizeToTray":
                    if (bool.TryParse(value, out bool tray)) settings.MinimizeToTray = tray;
                    break;
                case "ShowHandsFreeEndpoints":
                    if (bool.TryParse(value, out bool hfp)) settings.ShowHandsFreeEndpoints = hfp;
                    break;
                case "StartWithWindows":
                    if (bool.TryParse(value, out bool startup)) settings.StartWithWindows = startup;
                    break;
                case "AutoPromptDevices":
                    if (bool.TryParse(value, out bool autoPrompt)) settings.AutoPromptDevices = autoPrompt;
                    break;
                case "HotkeyModifiers":
                    if (uint.TryParse(value, out uint mods) && mods != 0) settings.HotkeyModifiers = mods;
                    break;
                case "HotkeyKey":
                    if (!string.IsNullOrWhiteSpace(value)) settings.HotkeyKey = value.Trim().ToUpperInvariant();
                    break;
            }
        }
        return settings;
    }

    public void SaveSettings(AppSettings settings)
    {
        using var conn = Open();
        using var tx = conn.BeginTransaction();
        SetKey(conn, tx, "ThemeMode", settings.ThemeMode);
        SetKey(conn, tx, "EngineMode", settings.EngineMode);
        SetKey(conn, tx, "TargetBufferMs", Math.Clamp(settings.TargetBufferMs, 20.0, 250.0).ToString(System.Globalization.CultureInfo.InvariantCulture));
        SetKey(conn, tx, "EnableDriftCompensation", settings.EnableDriftCompensation.ToString());
        SetKey(conn, tx, "MinimizeToTray", settings.MinimizeToTray.ToString());
        SetKey(conn, tx, "ShowHandsFreeEndpoints", settings.ShowHandsFreeEndpoints.ToString());
        SetKey(conn, tx, "StartWithWindows", settings.StartWithWindows.ToString());
        SetKey(conn, tx, "AutoPromptDevices", settings.AutoPromptDevices.ToString());
        SetKey(conn, tx, "HotkeyModifiers", (settings.HotkeyModifiers == 0 ? 0x0001u : settings.HotkeyModifiers).ToString());
        SetKey(conn, tx, "HotkeyKey", string.IsNullOrWhiteSpace(settings.HotkeyKey) ? "A" : settings.HotkeyKey.Trim().ToUpperInvariant());
        tx.Commit();
    }

    public Dictionary<string, SavedOutputProfile> LoadProfiles()
    {
        var result = new Dictionary<string, SavedOutputProfile>(StringComparer.OrdinalIgnoreCase);
        using var conn = Open();
        using var cmd = conn.CreateCommand();
        cmd.CommandText = """
            SELECT endpoint_id, display_name, selected, volume, is_muted, manual_delay_ms
            FROM output_profiles;
            """;
        using var reader = cmd.ExecuteReader();
        while (reader.Read())
        {
            var profile = new SavedOutputProfile
            {
                EndpointId = reader.GetString(0),
                DisplayName = reader.GetString(1),
                Selected = reader.GetInt32(2) != 0,
                Volume = Math.Clamp(reader.GetDouble(3), 0.0, 1.5),
                IsMuted = reader.GetInt32(4) != 0,
                ManualDelayMs = Math.Clamp(reader.GetDouble(5), 0.0, 1000.0)
            };
            result[profile.EndpointId] = profile;
        }
        return result;
    }

    public void UpsertProfile(SavedOutputProfile profile)
    {
        if (string.IsNullOrWhiteSpace(profile.EndpointId))
        {
            throw new ArgumentException("EndpointId must not be empty.", nameof(profile));
        }

        using var conn = Open();
        using var cmd = conn.CreateCommand();
        cmd.CommandText = """
            INSERT INTO output_profiles (endpoint_id, display_name, selected, volume, is_muted, manual_delay_ms, updated_utc)
            VALUES ($id, $name, $selected, $vol, $muted, $delay, $utc)
            ON CONFLICT(endpoint_id) DO UPDATE SET
                display_name = excluded.display_name,
                selected = excluded.selected,
                volume = excluded.volume,
                is_muted = excluded.is_muted,
                manual_delay_ms = excluded.manual_delay_ms,
                updated_utc = excluded.updated_utc;
            """;
        cmd.Parameters.AddWithValue("$id", profile.EndpointId);
        cmd.Parameters.AddWithValue("$name", profile.DisplayName);
        cmd.Parameters.AddWithValue("$selected", profile.Selected ? 1 : 0);
        cmd.Parameters.AddWithValue("$vol", Math.Clamp(profile.Volume, 0.0, 1.5));
        cmd.Parameters.AddWithValue("$muted", profile.IsMuted ? 1 : 0);
        cmd.Parameters.AddWithValue("$delay", Math.Clamp(profile.ManualDelayMs, 0.0, 1000.0));
        cmd.Parameters.AddWithValue("$utc", DateTimeOffset.UtcNow.ToString("O"));
        cmd.ExecuteNonQuery();
    }

    private SqliteConnection Open()
    {
        var conn = new SqliteConnection(_connectionString);
        conn.Open();
        return conn;
    }

    private static void SetKey(SqliteConnection conn, SqliteTransaction tx, string key, string value)
    {
        using var cmd = conn.CreateCommand();
        cmd.Transaction = tx;
        cmd.CommandText = """
            INSERT INTO app_settings (key, value) VALUES ($k, $v)
            ON CONFLICT(key) DO UPDATE SET value = excluded.value;
            """;
        cmd.Parameters.AddWithValue("$k", key);
        cmd.Parameters.AddWithValue("$v", value);
        cmd.ExecuteNonQuery();
    }
}
