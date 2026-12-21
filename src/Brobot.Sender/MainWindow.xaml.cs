using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Brobot.Connection;
using Brobot.Sender.Gba;
using Brobot.Sender.Thoughts;
using Drawing = System.Drawing;
using Forms = System.Windows.Forms;

namespace Brobot.Sender;

/// <summary>
/// The end-user-facing app for a Brobot someone has actually assembled —
/// branded "Peemo" to whoever's looking at it, even though the code/project
/// underneath keeps the Brobot name throughout. Runs quietly in the system
/// tray, and when opened shows only a checklist of what to send Brobot,
/// plus the Conexão card (Peemo's IP address on the local network) — Core is
/// only ever reachable over WiFi from this app now, not Serial/USB (see
/// BrobotConnection.cs's note on the ESP32-C3 SuperMini's native USB-CDC
/// port hanging .NET's SerialPort); Brobot.Display.Simulator still supports
/// Serial for a real Arduino/ESP32, this app just doesn't need it.
///
/// Closing the window (the X button) hides it back to the tray instead of
/// exiting — this is meant to run for the whole session. Only the tray
/// icon's "Sair" truly quits.
/// </summary>
public partial class MainWindow : Window
{
    // Local port the AI-thoughts bridge listens on for hook events (see
    // AiThoughtsListener). Fixed rather than user-configurable for now —
    // there's only one consumer (a Claude Code hook command) and nothing else
    // on the machine should be competing for it.
    private const int AiThoughtsPort = 5591;

    // Core reveals a message one character at a time at this rate
    // (TYPING_CHAR_INTERVAL_MS in BrobotCore/include/Face.h). Mirrored by hand
    // here, the same way IDisplay and Font5x7.CharAdvance already are, so this
    // app can work out how long a message of its own needs before it's been
    // fully said — see HoldAiMessagesWhileTyping. Nothing enforces the match;
    // if Core's rate changes, change it here too.
    private const int CoreTypingCharIntervalMs = 40;
    private const int AiMessageHoldMarginMs = 400; // typing finished vs. read comfortably are not the same instant

    private static readonly string AiEventLogPath = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
        "Brobot", "ai-events.log");
    private const long AiEventLogMaxBytes = 256 * 1024;

    // Separate from ai-events.log on purpose: that one is flooded by Core's
    // DIAG lines and self-truncates within hours, which erased the evidence
    // of Peemo resets. This one only gets connection/power transitions, and
    // keeps the previous file as .old instead of deleting it.
    private static readonly string ConnectionLogPath = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
        "Brobot", "connection.log");
    private const long ConnectionLogMaxBytes = 128 * 1024;

    private readonly BrobotConnection _connection;
    private readonly PeemoChat _chat;
    private Forms.NotifyIcon? _trayIcon;

    private readonly AchievementMonitor _achievements;
    private readonly Dictionary<string, (Border Card, TextBlock Icon, TextBlock Description, TextBlock Status)> _achievementCards = new();

    private readonly DailyReportTracker _dailyReport = new();

    // Pensamentos do Peemo (see specs/sender-thoughts.md) — always on, no
    // card or setting. The scheduler decides *when*, the director *which
    // source*, the history keeps Sender from repeating itself.
    private readonly ThoughtHistoryStore _thoughtHistory = new();
    private readonly ThoughtScheduler _thoughtScheduler = new(DateTime.Now);
    private readonly ThoughtDirector _thoughtDirector;
    private readonly SpaceMessages _spaceMessages;
    // Hold conditions and ThoughtContext inputs that nothing else tracked.
    private DateTime _lastNotificationSentAt = DateTime.MinValue; // UTC; see SendNotification
    private string? _currentGameName;
    private string? _lastGameName;
    private DateTime? _lastGameEndedAt;
    private DateTime? _lastMeetingEndedAt;
    private static readonly TimeSpan ThoughtAfterNotificationGap = TimeSpan.FromMinutes(2);
    private static readonly TimeSpan ThoughtAwayAfter = TimeSpan.FromMinutes(10);

    private WindowsMediaMonitor? _mediaMonitor;
    private bool _mediaFaceActive;

    // Re-checks YouTube tab focus on a short poll while WATCHING is a
    // YouTube tab — a plain tab switch away from an already-playing video
    // raises no SMTC event of its own (title/playback status don't
    // change), so relying only on WindowsMediaMonitor's own
    // NowPlayingChanged would leave the focused/background label (and
    // DailyReportTracker's video-time counter) stuck at whatever was true
    // the moment playback last started.
    private DispatcherTimer? _youTubeFocusTimer;
    private NowPlaying? _lastNowPlaying;
    // Dedupes SendWatchingMessage's own MSG — Core restarts a message's
    // typewriter animation on every MSG it receives, even an identical
    // one, so a 3s poll re-sending the same text would read as the message
    // flickering/retyping for no reason.
    private string? _lastWatchingMessage;
    // Same idea for the FACE half: re-sending FACE WATCHING/MUSIC on every
    // SMTC event restarts the face on Core too. Null once the media face
    // is cleared, so the next real playback always sends it again.
    private string? _lastMediaFace;
    // Whether YouTubeTabDetector has already matched a YouTube tab for the
    // current _lastNowPlaying. The UI Automation tab walk is flaky while
    // the user is interacting with the browser (a transient null mid-walk),
    // and without this the label would bounce between "YouTube: <title>"
    // and "<channel> - <title>" on every mouse move. Reset whenever the
    // now-playing item itself changes.
    private bool _nowPlayingIsYouTube;

    // TikTok/Instagram/Facebook never register an SMTC session just from
    // being open (confirmed live — scrolling a feed, or a muted-by-default
    // autoplay, raises nothing in GlobalSystemMediaTransportControlsSessionManager),
    // so unlike YouTube there's no NowPlayingChanged to hang a check off at
    // all — this timer is the only thing driving SocialMediaTabDetector,
    // running independently for as long as Mídia is checked.
    private DispatcherTimer? _socialMediaTimer;
    // Which site (if any) UpdateSocialMediaState last showed on Peemo's
    // screen — null once nothing social is focused, or once real media
    // (_lastNowPlaying) took the shared WATCHING slot back over. Tracked
    // separately from _lastWatchingMessage so the timer knows whether *it*
    // is the one that needs to clear the slot when social focus ends,
    // rather than clearing a real "now playing" message that took over in
    // the meantime.
    private string? _lastSocialSite;

    private NotificationMonitor? _notificationMonitor;
    private TeamsNotificationWatcher? _teamsWatcher;
    private readonly List<LiveCallMonitor> _liveCallMonitors = new();
    // Keyed by LiveCallAppDefinition.Name (e.g. "Teams", "Edge") -- more than
    // one app can be mid-call at once (Teams installed AND a Meet tab open),
    // so this is a set, not a single bool/label pair; FACE MEETING/MSG stay
    // up as long as it's non-empty, and clear only once every entry is gone.
    // SourceLabel is carried alongside the title since it's what Peemo's
    // message actually says the call is happening "in" (e.g. "Teams" vs
    // "Navegador" for either browser).
    private readonly Dictionary<string, (string SourceLabel, string Title)> _activeCalls = new();
    private bool _meetingFaceActive;
    private readonly AgendaTracker _agendaTracker = new();

    private GradleBuildLogMonitor? _gradleBuildMonitor;
    private MsBuildProcessMonitor? _msBuildProcessMonitor;

    private GameMonitor? _gameMonitor;
    private bool _gameFaceActive;

    // Only runs while a game is actually detected — Game Mode is the one
    // screen these numbers appear on, and polling hardware sensors every two
    // seconds for a display nobody is looking at would be pure waste.
    private SystemStatsMonitor? _statsMonitor;

    // Alertas de desempenho. Only runs while its checkbox is on *and* no
    // game is detected: a game pegging CPU/RAM is expected, not something
    // to nag about (and Game Mode's own STATS screen already shows the
    // numbers). With the Jogos card off there's no game detection at all,
    // so _gameRunning just stays false and alerts run unconditionally.
    private ResourceAlertMonitor? _resourceAlertMonitor;
    private bool _gameRunning;

    private WeatherMonitor? _weatherMonitor;
    private WeatherReading? _lastWeatherReading; // resent on reconnect (see UpdateConnectionStatus) instead of waiting out WeatherMonitor's own 30-min cycle
    private WeatherCondition? _lastWeatherCondition; // null = no baseline yet, so the very first reading never fires a "changed" alert
    private bool _wasConnected;
    // Core reboot detection over a USB port that never dropped (see OnRawLine
    // and TickUsbLink): last DIAG's uptime and arrival time. Core forgets
    // THEME/CLASSICCOLOR on reboot, and the keepalive silently re-enters USB
    // mode, so without this the Sender would never resend them.
    private long _lastCoreUptimeMs = -1;
    private DateTime _lastDiagAt = DateTime.MinValue;
    private static readonly TimeSpan DiagSilenceLimit = TimeSpan.FromSeconds(20);
    private DispatcherTimer? _clockTimer;

    // "Modo teste" — hidden behind a gesture on the wordmark rather than
    // shown as another card, because this app ships to whoever assembled a
    // Brobot and a raw command box in the middle of the checklist invites
    // breaking things. Clicks have to land within TestModeUnlockWindow of
    // each other, so ordinary stray clicks on the logo never accumulate
    // into an unlock.
    private const int TestModeUnlockClicks = 5;
    private static readonly TimeSpan TestModeUnlockWindow = TimeSpan.FromSeconds(2);
    private int _logoClickCount;
    private DateTime _lastLogoClick = DateTime.MinValue;
    private readonly List<string> _testCommandHistory = new();
    private int _testHistoryIndex = -1; // -1 = not currently browsing history

    private DispatcherTimer? _breakTimer;
    private DateOnly? _breakMorningFiredOn; // date each slot last fired on, so it fires once per day instead of every tick during that whole minute
    private DateOnly? _breakAfternoonFiredOn;

    private DispatcherTimer? _reportTimer;
    private DateOnly? _reportFiredOn; // same once-per-day guard as _breakMorningFiredOn, one slot instead of two

    private const uint VK_F10 = 0x79;
    private readonly GlobalHotkey _reportHotkey;

    // TAMAGOTCHI only: CTRL+SHIFT+L turns Peemo's light off/on (LIGHT OFF/ON
    // to Core). Registered only while that theme is selected — RegisterHotKey
    // would otherwise swallow the combo system-wide for every other app
    // (it's "select all occurrences" in VS Code, for one).
    private const uint VK_L = 0x4C;
    private GlobalHotkey? _lightHotkey;
    private bool _tamaLightOff;


    // Anti-Stress Pong: the timer covers the 5s gap between the "Vamos jogar
    // um pouco?" greeting and the actual PONG START, and is null once that's
    // fired. The hook is non-null exactly while a round can be in progress —
    // installed the moment PONG START is sent, disposed on Escape, on the
    // PONG OVER Core sends back when the round ends on its own, or on app exit.
    private DispatcherTimer? _pongStartTimer;
    private GlobalKeyboardHook? _pongHook;

    // Batalha RPG: same shape as the Pong fields above.
    private DispatcherTimer? _rpgStartTimer;
    private GlobalKeyboardHook? _rpgHook;

    // GBA streaming Phase 0 test (see specs/sender-gba.md and PROTOCOL.md's
    // STREAM/FRAME section) — a throwaway measurement tool behind Modo
    // teste, not the real feature: drives a synthetic moving pattern (a
    // scan bar over a static gradient) so full frames and row-diff-only
    // partial frames can both be exercised, and reports fps/RTT so Phase 1
    // (the real libretro/mGBA integration) knows whether row-diffs alone
    // are enough bandwidth-wise or RLE is needed on top.
    private const int GbaCanvasWidth = 160;
    private const int GbaCanvasHeight = 128;
    private const int GbaScanBarHeight = 8;
    private const int GbaFullFrameEveryNTicks = 30;

    private DispatcherTimer? _gbaStreamTimer;
    private bool _gbaStreamRunning;
    private int _gbaTick;
    private ushort _gbaSeq;
    // One frame in flight (see specs/sender-gba.md's "Frame pipeline"):
    // never send tick N+1 before FRAMEOK for tick N lands, so the link can
    // never build a backlog — a slow/stalled link just shows up as low
    // measured fps instead of growing latency.
    private bool _gbaAwaitingAck;
    private bool _gbaFrameWasFull;
    private DateTime _gbaFrameSentAt;
    private int _gbaScanBarRow;
    private int _gbaPrevScanBarRow = -1;
    private DateTime _gbaStreamStartedAt;
    private int _gbaFullFrameCount;
    private double _gbaFullFrameRttTotalMs;
    private int _gbaPartialFrameCount;
    private double _gbaPartialFrameRttTotalMs;

    // GBA live streaming test (Fases 2/3 — see specs/sender-gba.md): the
    // real libretro/mGBA pipeline, running continuously and streaming video
    // to Peemo, as opposed to the synthetic-pattern test above (Fase 0) or
    // the one-shot screenshot test (Fase 1). Mutually exclusive with the
    // synthetic test — both would fight over the same STREAM/FRAME channel
    // on Core's side otherwise.
    private GbaSession? _gbaLiveSession;

    // The real Mini Games GBA card (as opposed to the Modo teste harness
    // above): a keyboard hook dedicated to the emulator, installed only
    // while PlayGbaButton_Click's session is running and suppressing every
    // key it maps (see ConsoleProfile.KeyMap) — "esse botões devem ficar travados"
    // (exclusive to the emulator) was an explicit requirement, unlike Pong/
    // RPG's arrows, which deliberately still reach whatever else has focus.
    private GlobalKeyboardHook? _gbaHook;
    // (The keyboard -> pad mapping lives with each console: see
    // Gba/ConsoleProfile.cs.)

    private AiThoughtsListener? _aiThoughtsListener;
    private bool _aiThoughtFaceActive;
    private bool _aiStatsActive; // AISTATS is persistent on Core — see ClearAiStatsIfActive
    private DateTime _aiMessageHoldUntil = DateTime.MinValue; // see HoldAiMessagesWhileTyping

    private readonly DispatcherTimer _connectionStatusTimer;

    // Peemo's IP comes from the router's DHCP server, so it moves on its own —
    // a power cycle (Peemo's or the router's) can hand it a different address,
    // and the one saved in the Conexão card then points at nothing. Rather
    // than making that the user's problem, a failing connection eventually
    // triggers a sweep of the local network for Peemo (see PeemoDiscovery), and
    // whatever it finds replaces the saved address.
    //
    // Long enough that an ordinary blip (Peemo still booting, WiFi
    // reassociating, the router's DHCP renewing) resolves itself on
    // ConnectTcp's own 500ms retry loop first — sweeping is for the case
    // where the address is genuinely wrong, not for every hiccup.
    private static readonly TimeSpan SweepAfterFailingFor = TimeSpan.FromSeconds(8);

    // Peemo simply being switched off looks exactly like Peemo having moved,
    // and there's no way to tell them apart without sweeping. This is what
    // keeps that case from sweeping the network back-to-back forever.
    private static readonly TimeSpan SweepCooldown = TimeSpan.FromSeconds(30);

    // Where Peemo is, as far as this app knows — the source of truth the
    // Conexão card merely displays. It used to be the text in an editable
    // field, which is exactly what broke every time DHCP moved Peemo: the
    // address was only ever as right as whatever someone last typed. Now it
    // comes from settings on startup and from the sweep after that, and null
    // means "nowhere known yet", which is a cue to go looking rather than an
    // error.
    private string? _coreHost;
    private int _corePort = PeemoDiscovery.DefaultPort;

    // How Peemo is reached, chosen with the switch on the Conexão card and
    // exclusive: in WiFi mode USB is never touched, in USB mode neither the
    // network nor a sweep is. (It used to be automatic — USB first, WiFi as the
    // fallback — which left no way to say "USB, and tell me why it isn't
    // working" when the cable link misbehaved.)
    private enum LinkMode { Wifi, Usb }
    private LinkMode _linkMode = LinkMode.Wifi;
    // Setting the combo box from code (startup) must not run the switch handler.
    private bool _linkModeInitializing = true;
    // What the card says while USB mode has no connection: searching, or why it failed.
    private string _usbStatusText = "Procurando Peemo na USB...";

    // USB link (see TickUsbLink). In USB mode Core switches its WiFi off for as
    // long as the `HOST USB` keepalive below keeps arriving, and back on when it
    // stops.
    private static readonly TimeSpan UsbScanEvery = TimeSpan.FromSeconds(3);
    // Core drops WiFi back in after USB_HOST_TIMEOUT_MS (6s, Config.h); this has
    // to stay comfortably inside that.
    private static readonly TimeSpan UsbKeepaliveEvery = TimeSpan.FromSeconds(2);
    private DateTime _lastUsbScanAt = DateTime.MinValue;
    private DateTime _lastUsbKeepaliveAt = DateTime.MinValue;
    private bool _usbAttemptInFlight;
    private bool _wasSerialConnected;
    // Set by "Desconectar": nothing here reconnects on its own until "Conectar".
    private bool _userDisconnected;
    private string _usbPortName = "";
    private int _usbPortRotation;

    private DateTime? _connectingSince;
    private DateTime? _lastSweepFinishedAt;
    private CancellationTokenSource? _sweepCts;
    private bool _sweepRunning;

    // What the card shows while a sweep runs. Held as fields (rather than
    // written straight to the controls) so UpdateConnectionStatus stays the
    // single place that touches them — the same reason the status text has
    // one writer instead of being set optimistically from everywhere, which
    // is a bug this card already had once.
    private string _sweepProgressText = "Procurando Peemo na rede...";
    private string _sweepProbeAddress = "";

    // A sweep finishes ~254 probes in a couple of seconds; repainting on every
    // one is an unreadable blur. Repainting on a fixed clock instead of on
    // each report is what makes the count climb evenly: probes complete in
    // bursts (64 run at once, and unreachable addresses all time out
    // together), so a report-driven repaint inherits that lumpiness, while a
    // steady tick just shows wherever the sweep has got to.
    private static readonly TimeSpan SweepProgressTickInterval = TimeSpan.FromMilliseconds(333);
    private DispatcherTimer? _sweepProgressTimer;

    // A one-off message (bad address, sweep found nothing) that has to
    // survive _connectionStatusTimer's next tick — which is 200ms away and
    // would otherwise overwrite it with the polled status before anyone
    // could read it.
    private string _transientStatus = "";
    private DateTime _transientStatusUntil = DateTime.MinValue;

    public MainWindow()
    {
        InitializeComponent();

        _achievements = new AchievementMonitor();
        _achievements.Unlocked += OnAchievementUnlocked;
        BuildAchievementCards();

        _spaceMessages = new SpaceMessages(_thoughtHistory);
        IThoughtSource[] thoughtSources =
        {
            _spaceMessages,
            new RandomFactsMessages(_thoughtHistory),
            new OnThisDayMessages(_thoughtHistory),
            new WorkContextMessages(_thoughtHistory),
            new PeemoBaseMessages(_thoughtHistory),
        };
        _thoughtDirector = new ThoughtDirector(thoughtSources, _thoughtHistory);
        foreach (IBackgroundThoughtSource source in thoughtSources.OfType<IBackgroundThoughtSource>())
        {
            source.Start();
        }

        _dailyReport.VideoWatchMilestoneReached += OnVideoWatchMilestoneReached;
        _dailyReport.SocialWatchMilestoneReached += OnSocialWatchMilestoneReached;

        _agendaTracker.Changed += OnAgendaChanged;
        _agendaTracker.ReminderDue += OnAgendaReminderDue;
        _agendaTracker.Start();
        RefreshAgendaPanel();

        _connection = new BrobotConnection(Dispatcher);
        // BrobotConnection batches every incoming line into per-frame
        // draw-command batches for whoever wants them (Brobot Virtual
        // Display); this app has no use for those except the one
        // spontaneous "PONG OVER <score>" line Core writes when an
        // Anti-Stress round ends on its own (see OnFrameReceived).
        _connection.FrameReceived += OnFrameReceived;
        // FRAMEOK gates the next GBA frame, so it is delivered from the IO
        // thread directly instead of waiting for the UI thread (see
        // BrobotConnection.LineReceived).
        _connection.LineReceived += OnRawLine;
        // CHAT da placa CYD: a pergunta vem da placa e a IA e chamada daqui
        // (a placa nao consegue abrir essas conexoes seguras), ver PeemoChat.
        _chat = new PeemoChat(_connection, LogAiEvent);
        _connection.LineReceived += _chat.OnLine;

        SetupTrayIcon();
        Closing += MainWindow_Closing;
        LogConnection("Sender iniciado");
        Microsoft.Win32.SystemEvents.PowerModeChanged += (_, args) =>
            LogConnection($"energia do PC: {args.Mode}");

        // CTRL+SHIFT+F10, system-wide, so "check the partial Relatório"
        // works no matter what has focus (or whether this window is even
        // shown) — see GlobalHotkey's own header comment for why this isn't
        // built on GlobalKeyboardHook. Plain ALT+F10 was tried first and
        // dropped — confirmed live (RegisterHotKey returning false) that
        // something else on a real dev machine already owns it, most likely
        // OEM/laptop software grabbing a bare F-key combo, which is common
        // enough that a Ctrl+Shift modifier pair is safer by default.
        // Best-effort either way: if another app already owns the combo,
        // IsRegistered comes back false and this app just quietly doesn't
        // get the shortcut, same as every other optional signal here
        // (Afterburner, TeamsNotificationWatcher, ...).
        _reportHotkey = new GlobalHotkey(this, HotkeyModifiers.Control | HotkeyModifiers.Shift, VK_F10);
        if (_reportHotkey.IsRegistered)
        {
            _reportHotkey.Pressed += ShowPartialReport;
        }
        else
        {
            LogAiEvent("GlobalHotkey CTRL+SHIFT+F10 registration failed (combo already in use?).");
        }

        _connectionStatusTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(200) };
        _connectionStatusTimer.Tick += (_, _) => UpdateConnectionStatus();
        _connectionStatusTimer.Start();

        RestoreSettings();
    }

    /// <summary>
    /// Builds the Conquistas tab's 10 cards in code rather than hand-authored
    /// XAML like every other card in this app (see the comment on
    /// ConquistasPanel) — all ten are the same shape, so a loop over
    /// AchievementCatalog.All plus a dictionary of the four elements each
    /// card needs to update later (RefreshAchievementCard) replaces what
    /// would otherwise be ten near-identical blocks and forty named fields.
    /// Called once, from the constructor, after InitializeComponent (so
    /// ConquistasPanel and the shared styles below already exist).
    /// </summary>
    private void BuildAchievementCards()
    {
        foreach (Achievement achievement in AchievementCatalog.All)
        {
            var icon = new TextBlock
            {
                Text = "🔒",
                FontSize = 22,
                HorizontalAlignment = System.Windows.HorizontalAlignment.Center,
                VerticalAlignment = System.Windows.VerticalAlignment.Center,
            };
            var iconBadge = new Border
            {
                Style = (Style)FindResource("IconBadgeStyle"),
                Child = icon,
            };

            var title = new TextBlock { Text = achievement.Name, Style = (Style)FindResource("CardTitleStyle") };
            var description = new TextBlock { Style = (Style)FindResource("CardDescriptionStyle") };
            var status = new TextBlock { Style = (Style)FindResource("CardStatusStyle") };

            var textStack = new StackPanel { VerticalAlignment = System.Windows.VerticalAlignment.Center, Margin = new Thickness(16, 0, 0, 0) };
            textStack.Children.Add(title);
            textStack.Children.Add(description);
            textStack.Children.Add(status);

            var grid = new Grid();
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            Grid.SetColumn(iconBadge, 0);
            Grid.SetColumn(textStack, 1);
            grid.Children.Add(iconBadge);
            grid.Children.Add(textStack);

            var card = new Border { Style = (Style)FindResource("CardStyle"), Child = grid };

            ConquistasPanel.Children.Add(card);
            _achievementCards[achievement.Id] = (card, icon, description, status);

            RefreshAchievementCard(achievement);
        }
    }

    /// <summary>
    /// Repaints one achievement card from AchievementMonitor's own idea of
    /// whether it's unlocked — called once per card at startup (see
    /// BuildAchievementCards) and again from OnAchievementUnlocked the
    /// instant it actually unlocks. Locked cards show a lock icon and the
    /// criterion text (what to aim for); unlocked ones swap in the real
    /// emoji, the flavor quote, and the unlock date, at full opacity.
    /// </summary>
    private void RefreshAchievementCard(Achievement achievement)
    {
        if (!_achievementCards.TryGetValue(achievement.Id, out var views))
        {
            return;
        }

        DateTime? unlockedAt = _achievements.GetUnlockedAt(achievement.Id);
        bool unlocked = unlockedAt.HasValue;

        views.Card.Opacity = unlocked ? 1.0 : 0.4;
        views.Icon.Text = unlocked ? achievement.Emoji : "🔒";
        views.Description.Text = unlocked ? achievement.Quote : achievement.Description;
        views.Status.Text = unlocked ? $"Desbloqueada em {unlockedAt:dd/MM/yyyy}" : "Bloqueada";
    }

    /// <summary>
    /// AchievementMonitor can raise Unlocked from whatever thread called the
    /// triggering OnX/Tick — most already run on the UI thread via their own
    /// Dispatcher.Invoke further up the call chain, but this is kept
    /// explicit rather than relying on that.
    /// </summary>
    private void OnAchievementUnlocked(Achievement achievement)
    {
        Dispatcher.Invoke(() =>
        {
            RefreshAchievementCard(achievement);

            // ACHIEVEMENT rides the same top-priority notification tier
            // NOTIFY does (full-screen, 10s auto-clear — see PROTOCOL.md),
            // but with a second field: achievement.Id doubles as the wire
            // token Core's AchievementIcon parses, which is what picks the
            // unique accent on the shared trophy for this achievement.
            // Achievement.Emoji is WPF-only — Core's bitmap font has no
            // glyph for it, so it's left out of the text sent here.
            SendNotification(
                $"ACHIEVEMENT {achievement.Id} Conquista desbloqueada: {achievement.Name} - {achievement.Quote}");
        });
    }

    /// <summary>
    /// Full rebuild of the Agenda tab's rows from AgendaTracker.Items, same
    /// "just redraw everything" approach RefreshAchievementCard's caller
    /// uses at a coarser grain — the list here is at most a handful of
    /// meetings, so there's no real cost to clearing and rebuilding rather
    /// than diffing adds/removals by hand. Called once at startup and again
    /// every time AgendaTracker.Changed fires (an item added, deleted, or
    /// auto-expired after its own start time).
    /// </summary>
    private void RefreshAgendaPanel()
    {
        AgendaPanel.Children.Clear();

        IReadOnlyList<AgendaItem> items = _agendaTracker.Items;
        AgendaEmptyText.Visibility = items.Count == 0 ? Visibility.Visible : Visibility.Collapsed;

        foreach (AgendaItem item in items)
        {
            var time = new TextBlock
            {
                Text = item.When.ToString("HH:mm"),
                Style = (Style)FindResource("CardTitleStyle"),
                VerticalAlignment = System.Windows.VerticalAlignment.Center,
                Width = 56,
            };
            var title = new TextBlock
            {
                Text = item.Title,
                Style = (Style)FindResource("CardDescriptionStyle"),
                VerticalAlignment = System.Windows.VerticalAlignment.Center,
                TextWrapping = TextWrapping.Wrap,
                Margin = new Thickness(12, 0, 12, 0),
            };
            var deleteButton = new System.Windows.Controls.Button
            {
                Content = "Excluir",
                Style = (Style)FindResource("InstallButtonStyle"),
                Tag = item.Id,
            };
            deleteButton.Click += AgendaDeleteButton_Click;

            var grid = new Grid();
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            Grid.SetColumn(time, 0);
            Grid.SetColumn(title, 1);
            Grid.SetColumn(deleteButton, 2);
            grid.Children.Add(time);
            grid.Children.Add(title);
            grid.Children.Add(deleteButton);

            var row = new Border { Style = (Style)FindResource("CardStyle"), Child = grid };
            AgendaPanel.Children.Add(row);
        }
    }

    /// <summary>AgendaTracker.Changed can fire from its own DispatcherTimer tick — already the UI thread, but kept explicit like OnAchievementUnlocked.</summary>
    private void OnAgendaChanged()
    {
        Dispatcher.Invoke(RefreshAgendaPanel);
    }

    private void AgendaDeleteButton_Click(object sender, RoutedEventArgs e)
    {
        if (sender is System.Windows.Controls.Button { Tag: string id })
        {
            _agendaTracker.Remove(id);
        }
    }

    /// <summary>
    /// AgendaTracker's own 15/10/5/"Deu a hora" countdown line, independent
    /// of whatever NOTIFY the original meeting-detected toast already sent
    /// (see OnPcNotificationReceived's Meeting case) — this fires later,
    /// keyed off wall-clock time rather than the notification arriving.
    /// Plain READING, not MEETING's own camera icon: repeating that icon
    /// four times per meeting for what's really just a countdown ping felt
    /// like more than was asked for; only the text was specified.
    /// </summary>
    private void OnAgendaReminderDue(AgendaItem item, string message)
    {
        Dispatcher.Invoke(() =>
        {
            SendNotification($"NOTIFY READING {message}");
        });
    }

    private void MainWindow_Closing(object? sender, System.ComponentModel.CancelEventArgs e)
    {
        LogConnection("Sender fechando");
        e.Cancel = true;
        Hide();
    }

    /// <summary>
    /// The single source of truth for both the status text and the button's
    /// label/enabled-state — this used to only touch the status text, while
    /// the button's Content was set optimistically by whichever code path
    /// last called Connect/Disconnect and never corrected afterward. If the
    /// connection dropped on its own (the actual TCP session never reached
    /// Core, or Core closed it) the button was left stuck reading
    /// "Desconectar" while IsConnected was already false — clicking it then
    /// hit the wrong branch below (tried to reconnect instead of
    /// disconnecting anything), which read as "the button doesn't work".
    /// This was a real bug, fixed once.
    /// </summary>
    private void UpdateConnectionStatus()
    {
        bool connected = _connection.IsConnected;
        bool connecting = _connection.IsConnectingTcp;

        // Modo teste follows the same single source of truth as the Conexão
        // button rather than tracking the link itself — a parallel notion of
        // "are we connected" is exactly what left that button stuck reading
        // "Desconectar" once already.
        if (TesteCard.Visibility == Visibility.Visible)
        {
            TesteEnviarButton.IsEnabled = connected;
            TesteAtalhosPanel.IsEnabled = connected;
        }

        if (DateTime.Now < _transientStatusUntil)
        {
            ConnectionStatusText.Text = _transientStatus;
        }
        else if (connected)
        {
            ConnectionStatusText.Text = _connection.IsSerialConnected ? "Conectado via USB" : "Conectado";
        }
        else if (_connection.IsConnectingSerial)
        {
            ConnectionStatusText.Text = "Conectando via USB...";
        }
        else if (_linkMode == LinkMode.Usb)
        {
            ConnectionStatusText.Text = _usbStatusText;
        }
        else if (_sweepRunning)
        {
            // Takes precedence over "Conectando...": while a sweep runs, the
            // retry loop is usually still hammering an address already known
            // to be wrong, and the sweep is the part actually making progress.
            ConnectionStatusText.Text = _sweepProgressText;
        }
        else
        {
            ConnectionStatusText.Text = connecting ? "Conectando..." : "Desconectado";
        }

        // The address is a readout, never an input — Peemo's IP comes from the
        // sweep, and a stale hand-typed one is the whole problem this replaced.
        // It only ever shows an address that means something *right now*:
        // during a sweep, the one being probed; while connected, the one that
        // actually reached Peemo. Every other state shows nothing at all,
        // because the only address available then is one that is either
        // unproven or known not to work — and printing a dead address next to
        // "Conectando..." reads as if that address were the live one.
        ConnectionAddressText.Text = _sweepRunning
            ? _sweepProbeAddress
            : (_connection.IsSerialConnected
                ? _usbPortName
                : (connected && _coreHost != null ? $"{_coreHost}:{_corePort}" : ""));

        // A COM port name is short, so the column shrinks to fit it; an IP
        // keeps a fixed width so the sweep's ticking addresses don't jitter.
        ConnectionAddressText.Width = _connection.IsSerialConnected || ConnectionAddressText.Text.Length == 0
            ? double.NaN
            : 150;

        TickUsbLink();
        TryStartNetworkSweep(connected, connecting);

        // The label tracks *connected*, and nothing else. It used to read
        // "Desconectar" while merely connecting or sweeping too, on the
        // reasoning that those are things a click could call off — but
        // ConnectTcp retries forever, so a failed search left the button
        // saying "Desconectar" indefinitely with nothing connected to
        // disconnect from. Now anything short of a live connection reads
        // "Conectar", and clicking it means "try now" (see the click handler),
        // so the label and the action agree in every state.
        ConnectionButton.Content = connected ? "Desconectar" : "Conectar";
        // Disabled only while a sweep is actually in flight — it's the one
        // state where a second click would stack a duplicate search, and it
        // lasts a few seconds.
        ConnectionButton.IsEnabled = !_sweepRunning;

        // A freshly (re)connected Core — e.g. just rebooted, or was off when
        // this app started — has no idea what the weather badge should show
        // until told. WeatherMonitor itself doesn't know or care about the
        // connection at all (it just runs on its own 30-min timer), so
        // without this the badge would stay blank for up to 30 minutes after
        // a reconnect instead of picking up the last known reading right away.
        if (connected != _wasConnected) {
            LogConnection(connected
                ? $"CONECTADO via {(_connection.IsSerialConnected ? $"USB {_usbPortName}" : $"TCP {_coreHost}:{_corePort}")}"
                : $"DESCONECTADO (modo {_linkMode}, userDisconnected={_userDisconnected}; {_usbStatusText})");
        }
        if (connected && !_wasConnected && _lastWeatherReading is { } reading) {
            _connection.SendCommand($"WEATHER {reading.TempC} {reading.CoreConditionName}");
        }
        // Same reasoning as the weather resend above — THEME is another
        // persistent flag Core forgets on its own after a reboot. Any
        // non-DEFAULT selection needs resending; DEFAULT is already Core's
        // own boot default, same as the "Tela do Peemo" checkbox this replaced.
        if (connected && !_wasConnected && TemaComboBox.SelectedItem is ThemeManager.ThemeInfo currentTheme
            && currentTheme.CoreTheme != "DEFAULT") {
            _connection.SendCommand($"THEME {currentTheme.CoreTheme}");
            LogConnection($"reenviou THEME {currentTheme.CoreTheme}");
            // THEME resets Core's lights-off flag, so resend ours.
            if (_tamaLightOff)
            {
                _connection.SendCommand("LIGHT OFF");
            }
        }
        // CLASSICCOLOR is another persistent flag Core forgets on its own
        // reboot — same resend-if-non-default reasoning as THEME just
        // above. Resent regardless of which theme is currently selected:
        // Core just holds the value until CLASSIC actually reads it, same
        // as Personality::_classicColor does on its side.
        if (connected && !_wasConnected && ClassicColorComboBox.SelectedItem is ThemeManager.ClassicColorInfo currentColor
            && currentColor.Key != ThemeManager.DefaultClassicColor) {
            _connection.SendCommand($"CLASSICCOLOR {currentColor.CoreColor}");
            LogConnection($"reenviou CLASSICCOLOR {currentColor.CoreColor}");
        }
        // SOUND/SCANLINES are persistent flags too, and both default to ON
        // on Core (same as THEME's DEFAULT) — only the OFF case needs
        // resending after a reconnect, since ON is already what a freshly
        // booted/reconnected Core assumes on its own.
        if (connected && !_wasConnected && SonsCheckBox.IsChecked == false) {
            _connection.SendCommand("SOUND OFF");
        }
        if (connected && !_wasConnected && ScanlinesCheckBox.IsChecked == false) {
            _connection.SendCommand("SCANLINES OFF");
        }
        if (connected && !_wasConnected) {
            // A time-of-day greeting, same as Pausa/Clima's own canned
            // lines — picked here rather than on Core, since Core has no
            // RTC and no memory of previous days (see GreetingMessages).
            // Only the first connect of each calendar day greets; later
            // reconnects or restarts the same day stay quiet.
            string today = DateTime.Now.ToString("yyyy-MM-dd");
            SenderSettings greetingSettings = SenderSettings.Load();
            if (greetingSettings.LastConnectGreetingDate != today)
            {
                (string greetingFace, string greetingText) = GreetingMessages.ForConnect(DateTime.Now);
                SendNotification($"NOTIFY {greetingFace} {greetingText}");
                greetingSettings.LastConnectGreetingDate = today;
                greetingSettings.Save();
            }
            _achievements.OnConnected();
        }
        _achievements.Tick(connected);
        // Not gated on `connected` — meeting/media/game detection all
        // happen at the OS level, independent of whether Peemo is currently
        // reachable (see DailyReportTracker.Tick's own comment).
        // The GBA/SNES card's game runs inside this app, so GameMonitor can't
        // see it — its play time is fed in here, as long as the emulator is
        // really running (not merely a session whose ROM failed to load).
        _dailyReport.SetEmulatorGameActive(
            _gbaHook != null && _gbaLiveSession is { IsPlaying: true } playing
                ? ConsoleProfile.GameTitle(playing.RomPath)
                : null);
        _dailyReport.Tick();
        TickThoughts(connected);
        _wasConnected = connected;
    }

    /// <summary>
    /// Sends a full-screen notification line (NOTIFY / ACHIEVEMENT / REPORT)
    /// and remembers when — Pensamentos holds its turn for a couple of
    /// minutes after one, so a musing never lands right on top of it.
    /// </summary>
    private void SendNotification(string command)
    {
        _lastNotificationSentAt = DateTime.UtcNow;
        _connection.SendCommand(command);
    }

    /// <summary>
    /// Why Peemo shouldn't think out loud right now, or null when it can.
    /// A due slot that's held isn't skipped — it waits (see ThoughtScheduler).
    /// </summary>
    private string? ThoughtHoldReason(bool connected)
    {
        if (!connected) return "desconectado";
        if (_activeCalls.Count > 0) return "em reunião";
        if (_gameRunning) return "jogo aberto";
        if (_pongStartTimer != null || _pongHook != null || _rpgStartTimer != null || _rpgHook != null || _gbaStreamRunning || _gbaLiveSession?.IsRunning == true || _gbaHook != null) return "minijogo rodando";
        if (_aiThoughtFaceActive || DateTime.UtcNow < _aiMessageHoldUntil) return "mensagem da IA na tela";
        if (DateTime.UtcNow - _lastNotificationSentAt < ThoughtAfterNotificationGap) return "notificação recente";
        if (UserPresence.IdleTime > ThoughtAwayAfter) return "usuário ausente";
        return null;
    }

    private void TickThoughts(bool connected)
    {
        DateTime now = DateTime.Now;
        if (!_thoughtScheduler.IsDue(now) || ThoughtHoldReason(connected) != null)
        {
            return;
        }

        Thought? thought = _thoughtDirector.Pick(BuildThoughtContext(now));
        _thoughtScheduler.ScheduleNext(now);
        if (thought != null)
        {
            SpeakThought(thought, now);
        }
    }

    private ThoughtContext BuildThoughtContext(DateTime now)
    {
        bool devTools = BuildCheckBox.IsChecked == true;
        return new ThoughtContext(
            now,
            PeemoMood.At(now),
            _dailyReport.BuildReport(includeDevTools: devTools),
            _dailyReport.SocialMinutesBySite(),
            _dailyReport.GameMinutesByName(),
            ClimaCheckBox.IsChecked == true ? _lastWeatherReading : null,
            devTools,
            MediaCheckBox.IsChecked == true,
            GameCheckBox.IsChecked == true,
            NotificationsCheckBox.IsChecked == true,
            _lastGameName,
            _lastGameEndedAt,
            _lastMeetingEndedAt);
    }

    /// <summary>
    /// A plain foreground FACE + MSG, which Core clears by itself after the
    /// message has had its time (whatever tier was underneath comes back) —
    /// or, for a space thought, a full-screen NOTIFY SATELLITE/SPACE.
    /// </summary>
    private void SpeakThought(Thought thought, DateTime now)
    {
        if (thought.IsSpace)
        {
            SendNotification($"NOTIFY {thought.Face} {thought.Text}");
        }
        else
        {
            _connection.SendCommand($"FACE {thought.Face}");
            _connection.SendCommand($"MSG {thought.Text}");
        }
        _thoughtHistory.RecordSpoken(thought, thought.PhraseId, _thoughtDirector.CountsAsLastSource(thought), now);
        LogAiEvent($"Pensamento ({thought.Source}/{thought.Category}): {thought.Text}");
    }

    /// <summary>
    /// Runs on every status tick and only does anything for the chosen mode.
    /// USB mode: while USB is the live link, send Core the `HOST USB` keepalive
    /// that keeps its WiFi off; otherwise keep looking for a Peemo on the cable
    /// (every few seconds, forever — the cable may simply not be plugged in yet)
    /// and report what went wrong. WiFi mode: make sure no USB link lingers.
    /// </summary>
    private void TickUsbLink()
    {
        DateTime now = DateTime.Now;
        bool serialConnected = _connection.IsSerialConnected;
        bool serialConnecting = _connection.IsConnectingSerial;

        if (_linkMode == LinkMode.Wifi)
        {
            _usbAttemptInFlight = false;
            _wasSerialConnected = false;
            return;
        }

        if (_usbAttemptInFlight && !serialConnecting)
        {
            _usbAttemptInFlight = false;
            if (!serialConnected)
            {
                string reason = _connection.LastSerialFailure ?? "falha desconhecida ao abrir a USB";
                _usbStatusText = $"USB: {reason}";
                LogAiEvent($"[usb] {reason}");
                LogConnection($"falha ao abrir USB: {reason}");
            }
        }
        if (_wasSerialConnected && !serialConnected)
        {
            // Cable pulled (or Peemo reset) mid-session. Release the port so the
            // next attempt can open it.
            _usbStatusText = "USB desconectada — procurando o Peemo de novo...";
            LogConnection($"USB {_usbPortName} caiu no meio da sessão (cabo/reset do Peemo/suspensão)");
            _connection.Disconnect();
        }
        _wasSerialConnected = serialConnected;

        if (serialConnected)
        {
            // DIAG arrives every 5s while Core is in USB mode. Long silence on
            // a still-open port means Core left USB mode or rebooted; the
            // keepalive below pulls it back, but it has forgotten our settings.
            if (_lastDiagAt != DateTime.MinValue && now - _lastDiagAt > DiagSilenceLimit)
            {
                LogConnection($"Core ficou {(now - _lastDiagAt).TotalSeconds:F0}s sem DIAG com a USB aberta — reenviando tema/cor");
                _lastDiagAt = DateTime.MinValue;
                _lastCoreUptimeMs = -1;
                _wasConnected = false;
            }
            if (now - _lastUsbKeepaliveAt >= UsbKeepaliveEvery)
            {
                _lastUsbKeepaliveAt = now;
                _connection.SendCommand("HOST USB");
            }
            return;
        }

        if (serialConnecting || _userDisconnected || now - _lastUsbScanAt < UsbScanEvery)
        {
            return;
        }
        _lastUsbScanAt = now;
        TryStartUsb();
    }

    /// <summary>
    /// Opens the first Peemo-looking USB port (see PeemoUsbPorts) and lets
    /// BrobotConnection verify it with PING. False when nothing is plugged in.
    /// Everything about the outcome is picked up by TickUsbLink afterwards.
    /// </summary>
    private bool TryStartUsb()
    {
        IReadOnlyList<string> ports = PeemoUsbPorts.FindCandidates();
        if (ports.Count == 0)
        {
            _usbStatusText = "USB: nenhum Peemo encontrado — confira o cabo (tem que ser de dados)";
            return false;
        }

        _usbPortName = ports[_usbPortRotation++ % ports.Count];
        _usbAttemptInFlight = true;
        _lastDiagAt = DateTime.MinValue;
        _lastCoreUptimeMs = -1;
        _lastUsbKeepaliveAt = DateTime.MinValue;
        CancelNetworkSweep();
        _connection.ConnectSerial(_usbPortName, verifyPeemo: true);
        return true;
    }

    /// <summary>Starts reaching Peemo the way the switch says — the one place that knows what each mode means.</summary>
    private void StartConnectionForMode()
    {
        _userDisconnected = false;
        if (_linkMode == LinkMode.Usb)
        {
            ConnectionDescriptionText.Text = "Conectado direto pelo cabo USB";
            _usbStatusText = "Procurando Peemo na USB...";
            _lastUsbScanAt = DateTime.Now;
            TryStartUsb();
            return;
        }

        ConnectionDescriptionText.Text = "O Peemo é encontrado sozinho na sua rede";
        if (_coreHost != null)
        {
            _connection.ConnectTcp(_coreHost, _corePort);
        }
        else
        {
            StartNetworkSweep(trustPreviousAddress: false);
        }
    }

    private void ConnectionModeComboBox_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_linkModeInitializing
            || ConnectionModeComboBox.SelectedItem is not ComboBoxItem { Tag: string tag })
        {
            return;
        }

        LinkMode mode = tag == "Usb" ? LinkMode.Usb : LinkMode.Wifi;
        if (mode == _linkMode)
        {
            return;
        }

        // Tear the old link down completely before the new one starts: nothing
        // of the previous mode may keep running (a sweep, a TCP retry loop, an
        // open COM port).
        _linkMode = mode;
        CancelNetworkSweep();
        _connection.Disconnect();
        _connectingSince = null;
        _usbAttemptInFlight = false;
        _wasSerialConnected = false;
        PersistConnectionMode(mode);
        StartConnectionForMode();
        UpdateConnectionStatus();
    }

    private static void PersistConnectionMode(LinkMode mode)
    {
        try
        {
            SenderSettings settings = SenderSettings.Load();
            settings.ConnectionMode = mode == LinkMode.Usb ? "Usb" : "Wifi";
            settings.Save();
        }
        catch (Exception)
        {
            // The choice still holds for this run; worst case it isn't remembered.
        }
    }

    /// <summary>
    /// Starts a network sweep once the connection has been failing long
    /// enough that the saved address itself is the likely problem (see
    /// SweepAfterFailingFor). Called from the status poll rather than from a
    /// failure callback because BrobotConnection has no "gave up" event —
    /// ConnectTcp retries forever by design, so "how long has this been
    /// getting nowhere" is something only the poller can notice.
    /// </summary>
    private void TryStartNetworkSweep(bool connected, bool connecting)
    {
        if (connected)
        {
            _connectingSince = null;
            return;
        }

        if (!connecting)
        {
            // Disconnected on purpose — nothing is trying, so there's nothing
            // failing to recover from.
            _connectingSince = null;
            return;
        }

        _connectingSince ??= DateTime.Now;

        if (_sweepRunning
            || DateTime.Now - _connectingSince.Value < SweepAfterFailingFor
            || (_lastSweepFinishedAt is { } lastSweep && DateTime.Now - lastSweep < SweepCooldown))
        {
            return;
        }

        // Mid-session recovery: whatever address this was using was reaching
        // Peemo until moments ago, so it's worth probing first.
        StartNetworkSweep(trustPreviousAddress: true);
    }

    /// <summary>
    /// Sweeps the local network for Peemo and, if it finds one, repoints the
    /// connection (and the saved address) at it. async void because it's
    /// driven by UI events/timers exactly like a click handler is; everything
    /// after each await is back on the UI thread, so touching controls and
    /// _connection here is safe.
    /// </summary>
    /// <param name="trustPreviousAddress">
    /// Whether the address currently in use gets probed first and, if it
    /// answers but won't identify itself, accepted anyway (see PeemoDiscovery).
    /// True for a mid-session recovery, where that address was demonstrably
    /// Peemo moments ago. False at startup: the app may have been closed for
    /// days, Peemo may have moved, and DHCP may well have handed that address
    /// to something else entirely — in which case trusting it would mean
    /// adopting a stranger. A clean startup sweep costs ~2.5s and can't make
    /// that mistake.
    /// </param>
    private async void StartNetworkSweep(bool trustPreviousAddress)
    {
        _sweepRunning = true;
        _sweepCts = new CancellationTokenSource();
        CancellationToken token = _sweepCts.Token;
        _sweepProgressText = "Procurando Peemo na rede...";
        _sweepProbeAddress = "";
        _sweepProgressTimer = new DispatcherTimer { Interval = SweepProgressTickInterval };
        _sweepProgressTimer.Tick += (_, _) => UpdateConnectionStatus();
        _sweepProgressTimer.Start();
        UpdateConnectionStatus();

        // The port comes from whatever Peemo was last reached on, so a device
        // set up on a non-default port keeps being found there; a fresh
        // install with nothing known falls back to Core's own default. The
        // port survives even an untrusted startup sweep — an address goes
        // stale on its own, a port doesn't.
        string? previousHost = trustPreviousAddress ? _coreHost : null;
        int port = _corePort > 0 ? _corePort : PeemoDiscovery.DefaultPort;

        // Constructed on the UI thread, so it marshals every report back here
        // by itself — the sweep reports from whichever thread pool thread
        // finished a probe, and none of them may touch these fields directly.
        var progress = new Progress<PeemoDiscovery.SweepProgress>(OnSweepProgress);

        string? found = null;
        bool sweepCancelled;
        try
        {
            found = await PeemoDiscovery.FindAsync(port, previousHost, progress, token);
        }
        catch (Exception)
        {
            // A sweep failing outright (an adapter yanked mid-scan, say) is
            // just a sweep that found nothing — never a reason to take down
            // the tray app.
        }
        finally
        {
            // Read before disposing the source: a CancellationToken whose
            // CancellationTokenSource has already been disposed is not safe to
            // keep querying.
            sweepCancelled = token.IsCancellationRequested;
            _sweepRunning = false;
            _lastSweepFinishedAt = DateTime.Now;
            _sweepCts?.Dispose();
            _sweepCts = null;
            _sweepProgressTimer?.Stop();
            _sweepProgressTimer = null;
        }

        if (sweepCancelled)
        {
            // The user hit Desconectar while this was running; acting on the
            // result now would reconnect behind their back.
            return;
        }

        if (found == null)
        {
            ShowTransientStatus("Peemo não encontrado na rede");
            return;
        }

        _coreHost = found;
        _corePort = port;
        if (_linkMode == LinkMode.Usb)
        {
            // Switched to USB while the sweep ran: the address is still worth
            // keeping for when WiFi is chosen again, but it is not connected to.
            PersistDiscoveredAddress(found, port);
            return;
        }
        _connection.ConnectTcp(found, port);
        // The retry clock restarts with the new address — without this, the
        // elapsed time from the old one carries over and the cooldown is all
        // that stands between this and an immediate second sweep.
        _connectingSince = null;
        PersistDiscoveredAddress(found, port);
        UpdateConnectionStatus();
    }

    /// <summary>
    /// Records where the sweep has got to, without painting anything — the
    /// 3-times-a-second tick below is what puts it on screen. Always called on
    /// the UI thread (see the Progress&lt;T&gt; that feeds it), so these fields
    /// need no locking against the tick that reads them.
    /// </summary>
    private void OnSweepProgress(PeemoDiscovery.SweepProgress progress)
    {
        if (!_sweepRunning)
        {
            // A cancelled sweep's last few probes can still report after the
            // card has moved on to showing something else.
            return;
        }

        _sweepProbeAddress = progress.Address.ToString();
        _sweepProgressText = $"Procurando Peemo... {progress.Completed}/{progress.Total}";
    }

    private void CancelNetworkSweep()
    {
        _sweepCts?.Cancel();
        _sweepRunning = false;
        _sweepProgressTimer?.Stop();
        _sweepProgressTimer = null;
    }

    private void ShowTransientStatus(string text)
    {
        _transientStatus = text;
        _transientStatusUntil = DateTime.Now.AddSeconds(4);
        ConnectionStatusText.Text = text;
    }

    /// <summary>
    /// Writes a swept-out address straight to the settings file, without
    /// waiting for "Salvar configurações". Unlike every other setting there,
    /// this isn't a preference the user chose — it's a fact about where Peemo
    /// currently is, and leaving it unsaved would mean re-sweeping the whole
    /// network on every launch. Load-then-mutate-then-save, so the checkbox
    /// state already on disk is carried through untouched rather than
    /// overwritten with whatever the UI happens to show right now.
    /// </summary>
    private static void PersistDiscoveredAddress(string host, int port)
    {
        try
        {
            SenderSettings settings = SenderSettings.Load();
            settings.TcpHost = host;
            settings.TcpPort = port;
            settings.Save();
        }
        catch (Exception)
        {
            // Worst case the address is swept for again next launch — not
            // worth interrupting a connection that just started working.
        }
    }

    private void ConnectionButton_Click(object sender, RoutedEventArgs e)
    {
        if (_connection.IsConnected)
        {
            CancelNetworkSweep();
            _userDisconnected = true;
            _connection.Disconnect();
            _connectingSince = null;
            _wasSerialConnected = false;
            _usbAttemptInFlight = false;
            _usbStatusText = "USB desconectada";
            UpdateConnectionStatus();
            return;
        }

        _userDisconnected = false;
        if (_linkMode == LinkMode.Usb)
        {
            // "Conectar" in USB mode: look for the cable right now instead of
            // waiting for the next scan.
            StartConnectionForMode();
            UpdateConnectionStatus();
            return;
        }

        if (_sweepRunning)
        {
            // The button is disabled in this state; this only guards against a
            // click that slipped through between a sweep starting and the
            // status poll repainting.
            return;
        }

        if (_coreHost != null && !_connection.IsConnectingTcp)
        {
            // A known address and nothing currently trying it — worth one
            // direct shot before searching the whole network. This is the
            // reconnect-after-Desconectar path, where the address was reaching
            // Peemo minutes ago. ConnectTcp retries on its own every 500ms and
            // never throws synchronously, so nothing is set optimistically
            // here; if the address has gone stale, TryStartNetworkSweep turns
            // those retries into a sweep after SweepAfterFailingFor.
            _connection.ConnectTcp(_coreHost, _corePort);
            UpdateConnectionStatus();
            return;
        }

        // Either nothing is known, or the known address is already being
        // retried and getting nowhere — in both cases the useful meaning of
        // "Conectar" is "search now", skipping the wait TryStartNetworkSweep
        // would otherwise impose. Untrusting on purpose: if that address were
        // going to work, the retry loop would already have connected.
        StartNetworkSweep(trustPreviousAddress: false);
    }

    private void HoraCheckBox_CheckedChanged(object sender, RoutedEventArgs e)
    {
        if (HoraCheckBox.IsChecked == true)
        {
            // TIME has no "changed" event to react to, it's just pushed on a
            // fixed cadence — every second, not every minute, so the clock
            // doesn't sit up to 59s stale right after being turned on.
            _clockTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
            _clockTimer.Tick += (_, _) => SendClock();
            _clockTimer.Start();
            SendClock();
        }
        else
        {
            _clockTimer?.Stop();
            _clockTimer = null;
            _connection.SendCommand("TIME");
        }
    }

    private void SendClock() => _connection.SendCommand($"TIME {DateTime.Now:HH:mm}");

    private void ClimaCheckBox_CheckedChanged(object sender, RoutedEventArgs e)
    {
        if (ClimaCheckBox.IsChecked == true)
        {
            _weatherMonitor = new WeatherMonitor();
            _weatherMonitor.WeatherUpdated += OnWeatherUpdated;
            _weatherMonitor.StatusChanged += OnWeatherStatusChanged;
            _weatherMonitor.Start();
        }
        else
        {
            _weatherMonitor?.Dispose();
            _weatherMonitor = null;
            _lastWeatherReading = null; // otherwise a later reconnect would resend a badge the user just turned off
            _lastWeatherCondition = null; // re-checking later should start a fresh baseline, not "changed" against a stale value
            ClimaStatusText.Text = string.Empty;
            _connection.SendCommand("WEATHER");
        }
    }

    private void OnWeatherUpdated(WeatherReading? reading)
    {
        // WeatherMonitor raises this off its own background loop, not the UI thread.
        Dispatcher.Invoke(() =>
        {
            if (reading == null)
            {
                return; // StatusChanged already reported the failure; leave the last-good badge showing
            }

            // The badge update goes out FIRST, before any alert. Core picks
            // the alert's artwork from the WeatherCondition this command
            // stores (see Face.cpp's drawWeatherNotification) rather than
            // from anything on the NOTIFY line, so sending them the other
            // way round would illustrate the alert with the *previous*
            // condition — raining while the umbrella screen still showed
            // yesterday's sun.
            _lastWeatherReading = reading;
            _connection.SendCommand($"WEATHER {reading.TempC} {reading.CoreConditionName}");

            // Only alert on an actual change — _lastWeatherCondition is null
            // on the very first reading after Start() (nothing to compare
            // against yet), and most 30-min polls just confirm the same
            // condition as before.
            //
            // This used to be a FACE NEUTRAL + MSG pair, which landed in the
            // same tier as AI activity and so could be buried by it. It's a
            // notification now: top priority, its own full-screen artwork,
            // and it clears itself — which also retires the FACE NEUTRAL,
            // whose only job was to claim a tier so the MSG wouldn't be
            // routed somewhere else by _lastCommandTier.
            if (_lastWeatherCondition.HasValue && _lastWeatherCondition.Value != reading.Condition)
            {
                SendNotification($"NOTIFY WEATHER {WeatherAlerts.RandomFor(reading.Condition)}");
            }
            _lastWeatherCondition = reading.Condition;
        });
    }

    private void OnWeatherStatusChanged(string status)
    {
        Dispatcher.Invoke(() => ClimaStatusText.Text = status);
    }

    private void PausaCheckBox_CheckedChanged(object sender, RoutedEventArgs e)
    {
        if (PausaCheckBox.IsChecked == true)
        {
            // Re-armed every time the box is checked, but only for whichever
            // slot(s) haven't happened yet today — a slot whose time already
            // passed gets marked as fired immediately instead of null, or
            // CheckBreakTime's very next tick would see "haven't fired today"
            // + "now >= target" and fire right away, no matter how long ago
            // the target time actually was. This was a real bug: checking
            // Pausa at, say, 20:00 with a 10:00 morning slot fired the
            // reminder instantly instead of waiting for tomorrow's 10:00.
            DateTime now = DateTime.Now;
            DateOnly today = DateOnly.FromDateTime(now);
            TimeOnly nowTime = TimeOnly.FromDateTime(now);

            _breakMorningFiredOn = (TryParseTime(PausaManhaTextBox.Text, out TimeOnly morning) && nowTime >= morning)
                ? today : (DateOnly?)null;
            _breakAfternoonFiredOn = (TryParseTime(PausaTardeTextBox.Text, out TimeOnly afternoon) && nowTime >= afternoon)
                ? today : (DateOnly?)null;

            _breakTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
            _breakTimer.Tick += (_, _) => CheckBreakTime();
            _breakTimer.Start();
            PausaStatusText.Text = string.Empty;
        }
        else
        {
            _breakTimer?.Stop();
            _breakTimer = null;
            PausaStatusText.Text = string.Empty;
        }
    }

    /// <summary>
    /// Ticks every second (TIME/clock's own cadence — there's no "it's now
    /// HH:mm" event to react to) comparing wall-clock time against the two
    /// configured slots. Each slot tracks the date it last fired on so it
    /// fires exactly once per day instead of on every tick during that whole
    /// minute. FACE COFFEE isn't sticky on Core (auto-reverts like any other
    /// foreground expression), so there's nothing to explicitly clear here or
    /// on uncheck, unlike MUSIC/WATCHING/PLAYING/THINKING.
    /// </summary>
    private void CheckBreakTime()
    {
        DateTime now = DateTime.Now;
        DateOnly today = DateOnly.FromDateTime(now);
        TimeOnly nowTime = TimeOnly.FromDateTime(now);

        if (TryParseTime(PausaManhaTextBox.Text, out TimeOnly morning)
            && _breakMorningFiredOn != today && nowTime >= morning)
        {
            _breakMorningFiredOn = today;
            SendBreakReminder();
        }

        if (TryParseTime(PausaTardeTextBox.Text, out TimeOnly afternoon)
            && _breakAfternoonFiredOn != today && nowTime >= afternoon)
        {
            _breakAfternoonFiredOn = today;
            SendBreakReminder();
        }
    }

    /// <summary>
    /// Sends one NOTIFY line rather than the FACE+MSG pair this used to,
    /// which is what puts the reminder on Core's top-priority notification
    /// tier: it takes the whole screen for a few seconds, outranks even AI
    /// activity, and expires by itself (see PROTOCOL.md's NOTIFY). Atomic
    /// on purpose — a two-command form could be caught half-applied, and a
    /// lone MSG would route by Core's _lastCommandTier instead.
    ///
    /// Note this app still doesn't decide what a break reminder *looks*
    /// like: it says "this is a notification, the expression is COFFEE,
    /// here's the text", and Core owns the screen it turns into.
    /// </summary>
    private void SendBreakReminder()
    {
        string message = PausaMessages.RandomNow();
        SendNotification($"NOTIFY COFFEE {message}");
        PausaStatusText.Text = $"Último lembrete: {message}";
        _achievements.OnBreakReminderSent();
    }

    private static bool TryParseTime(string text, out TimeOnly time) =>
        TimeOnly.TryParseExact(text.Trim(), "HH:mm", CultureInfo.InvariantCulture, DateTimeStyles.None, out time);

    /// <summary>Same shape as PausaCheckBox_CheckedChanged, one slot instead of two.</summary>
    private void RelatorioCheckBox_CheckedChanged(object sender, RoutedEventArgs e)
    {
        if (RelatorioCheckBox.IsChecked == true)
        {
            DateTime now = DateTime.Now;
            DateOnly today = DateOnly.FromDateTime(now);
            TimeOnly nowTime = TimeOnly.FromDateTime(now);

            _reportFiredOn = (TryParseTime(RelatorioHoraTextBox.Text, out TimeOnly target) && nowTime >= target)
                ? today : (DateOnly?)null;

            _reportTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
            _reportTimer.Tick += (_, _) => CheckReportTime();
            _reportTimer.Start();
            RelatorioStatusText.Text = string.Empty;
        }
        else
        {
            _reportTimer?.Stop();
            _reportTimer = null;
            RelatorioStatusText.Text = string.Empty;
        }
    }

    private void CheckReportTime()
    {
        DateTime now = DateTime.Now;
        DateOnly today = DateOnly.FromDateTime(now);
        TimeOnly nowTime = TimeOnly.FromDateTime(now);

        if (TryParseTime(RelatorioHoraTextBox.Text, out TimeOnly target)
            && _reportFiredOn != today && nowTime >= target)
        {
            _reportFiredOn = today;
            SendDailyReport();
        }
    }

    /// <summary>
    /// One NOTIFY line, same atomic-and-top-priority reasoning as
    /// SendBreakReminder — the report is exactly the kind of thing Peemo
    /// should interrupt you for. DailyReportScoring decides the rating,
    /// DailyReportMessages picks the line/face that go with it; this method
    /// only formats the numbers and sends what it's handed.
    /// </summary>
    private void SendDailyReport() => SendReport("Relatório do dia!");

    /// <summary>
    /// DailyReportTracker.VideoWatchMilestoneReached's handler — same
    /// atomic NOTIFY shape as SendBreakReminder, fired every 15 minutes of
    /// *focused* YouTube watching (see the tracker's own comment on why).
    /// FACE NEUTRAL rather than something judgier (SAD/ANGRY): this is a
    /// screen-time nudge, not a scolding. The minutes penalty this racks up
    /// lives in DailyReportScoring, not here — this method only ever says
    /// what Peemo shows, never what it means for the score.
    /// </summary>
    private void OnVideoWatchMilestoneReached(int minutes)
    {
        Dispatcher.Invoke(() =>
        {
            SendNotification($"NOTIFY NEUTRAL {AlertMessages.ForVideoWatch(minutes)}");
        });
    }

    /// <summary>DailyReportTracker.SocialWatchMilestoneReached's handler — same shape as OnVideoWatchMilestoneReached, its own wording per product decision (YouTube stays "assistindo", social media gets its own phrase).</summary>
    private void OnSocialWatchMilestoneReached(int minutes)
    {
        Dispatcher.Invoke(() =>
        {
            SendNotification($"NOTIFY NEUTRAL {AlertMessages.ForSocialWatch(minutes)}");
        });
    }

    /// <summary>
    /// CTRL+SHIFT+F10's handler (see GlobalHotkey in the constructor) —
    /// same REPORT line as the scheduled 18h report and whatever
    /// DailyReportTracker has accumulated *so far*: BuildReport() is a
    /// plain read with no notion of "final", so there's no heading to add
    /// here — just the casual phrase, same as the scheduled one minus its
    /// "Relatório do dia!" label. Deliberately doesn't touch
    /// _reportFiredOn — checking in early must not skip today's scheduled
    /// report later.
    /// </summary>
    private void ShowPartialReport() => SendReport(null);

    /// <summary>
    /// Sends the structured REPORT line (see PROTOCOL.md) instead of a
    /// hand-formatted NOTIFY string — Core owns the six stat lines'
    /// wording/layout (drawReportNotification in Face.cpp), Sender only
    /// ever hands over today's numbers plus whatever trailing text types
    /// in below them. `heading`, when given, is what tells a scheduled 18h
    /// report apart from an on-demand one on Peemo's own screen; null means
    /// just the casual phrase, no label in front of it.
    /// </summary>
    private void SendReport(string? heading)
    {
        DailyReportResult result = _dailyReport.BuildReport(includeDevTools: BuildCheckBox.IsChecked == true);
        string message = DailyReportMessages.RandomFor(result.Rating);
        string ratingToken = DailyReportMessages.WireToken(result.Rating);
        string ratingLabel = DailyReportMessages.RatingLabel(result.Rating);
        string text = string.IsNullOrEmpty(heading) ? message : $"{heading} {message}";

        // -1 tells Core to leave the Builds/Commits lines out entirely (see
        // REPORT in PROTOCOL.md) — with Ferramentas de Dev off there's no
        // build/git monitoring, so a 0 there would be misleading.
        string devFields = result.DevToolsIncluded
            ? $"{result.BuildSuccessCount} {result.BuildFailCount} {result.CommitCount}"
            : "-1 -1 -1";
        string command = $"REPORT {devFields} " +
            $"{Math.Round(result.MeetingMinutes)} {Math.Round(result.MediaMinutes)} {Math.Round(result.VideoFocusedMinutes)} " +
            $"{Math.Round(result.SocialFocusedMinutes)} {Math.Round(result.GameMinutes)} {ratingToken} {text}";

        SendNotification(command);
        RelatorioStatusText.Text = $"Último relatório: {ratingLabel}";
    }

    private async void MediaCheckBox_CheckedChanged(object sender, RoutedEventArgs e)
    {
        if (MediaCheckBox.IsChecked == true)
        {
            _mediaMonitor = new WindowsMediaMonitor();
            _mediaMonitor.NowPlayingChanged += OnNowPlayingChanged;
            try
            {
                await _mediaMonitor.StartAsync();
                MediaStatusText.Text = "Aguardando algo tocar...";
            }
            catch (Exception ex)
            {
                MediaStatusText.Text = $"Falha ao observar mídia: {ex.Message}";
                MediaCheckBox.IsChecked = false;
            }

            // Independent of WindowsMediaMonitor's own events — see
            // SocialMediaTabDetector's header comment for why TikTok/
            // Instagram/Facebook need polling instead of an SMTC hook.
            StartSocialMediaTimer();
        }
        else
        {
            _mediaMonitor?.Dispose();
            _mediaMonitor = null;
            MediaStatusText.Text = string.Empty;
            ClearMediaFaceIfActive();
            StopYouTubeFocusTimer();
            StopSocialMediaTimer();
            _lastNowPlaying = null;
            _achievements.SetMusicActive(false);
            _dailyReport.SetMediaActive(false);
            _dailyReport.SetVideoFocused(false);
            _dailyReport.SetSocialFocused(null);
        }
    }

    private void StartSocialMediaTimer()
    {
        if (_socialMediaTimer != null)
        {
            return;
        }
        _socialMediaTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(5) };
        _socialMediaTimer.Tick += (_, _) => UpdateSocialMediaState();
        _socialMediaTimer.Start();
    }

    private void StopSocialMediaTimer()
    {
        _socialMediaTimer?.Stop();
        _socialMediaTimer = null;
        _lastSocialSite = null;
    }

    /// <summary>
    /// Shows "Navegando na rede social: &lt;Site&gt;" on the same shared
    /// FACE WATCHING/MSG slot media already uses — a deliberate simplicity
    /// tradeoff, not an oversight: MEETING once shared that exact slot with
    /// MUSIC/WATCHING and a video starting mid-call silently overwrote the
    /// meeting message (see PROTOCOL.md's MEETING notes), which is why it
    /// got its own tier. Reusing the slot here means real media (`_lastNowPlaying`
    /// non-null) always wins over a social message when both are true at
    /// once — accepted on purpose rather than adding a new Core tier just
    /// for this.
    /// </summary>
    private void UpdateSocialMediaState()
    {
        string? site = SocialMediaTabDetector.TryFindFocusedSite();
        _dailyReport.SetSocialFocused(site);

        if (_lastNowPlaying != null)
        {
            // Real media already owns the slot — OnNowPlayingChanged is the
            // authority for it, this tick just leaves it alone.
            _lastSocialSite = null;
            return;
        }

        if (site != null)
        {
            string message = $"Navegando na rede social: {site}";
            if (message != _lastWatchingMessage)
            {
                _lastWatchingMessage = message;
                SendMediaFace("WATCHING");
                _connection.SendCommand($"MSG {message}");
                MediaStatusText.Text = message;
                _mediaFaceActive = true;
            }
        }
        else if (_lastSocialSite != null)
        {
            // We were the one showing a social message and the focused tab
            // moved on — clear it (no real media took over, or this tick
            // would have returned above already).
            ClearMediaFaceIfActive();
        }

        _lastSocialSite = site;
    }

    private void OnNowPlayingChanged(NowPlaying? nowPlaying)
    {
        // WindowsMediaMonitor raises this off the WinRT event thread, not the UI thread.
        Dispatcher.Invoke(() =>
        {
            if (!Equals(nowPlaying, _lastNowPlaying))
            {
                _nowPlayingIsYouTube = false;
            }
            _lastNowPlaying = nowPlaying;

            if (nowPlaying == null)
            {
                MediaStatusText.Text = "Nada tocando";
                ClearMediaFaceIfActive();
                StopYouTubeFocusTimer();
                _achievements.SetMusicActive(false);
                _dailyReport.SetMediaActive(false);
                _dailyReport.SetVideoFocused(false);
                return;
            }

            SendMediaFace(nowPlaying.IsLikelyAudioOnly ? "MUSIC" : "WATCHING");

            if (nowPlaying.IsLikelyAudioOnly)
            {
                StopYouTubeFocusTimer();
                _dailyReport.SetVideoFocused(false);
                string message = $"{nowPlaying.Artist} - {nowPlaying.Title}";
                if (message != _lastWatchingMessage)
                {
                    _lastWatchingMessage = message;
                    _connection.SendCommand($"MSG {message}");
                    MediaStatusText.Text = message;
                }
            }
            else
            {
                StartYouTubeFocusTimer();
                SendWatchingMessage(nowPlaying);
            }

            _mediaFaceActive = true;
            // Audiophile is specifically about music, not video — WATCHING
            // (a browser tab, VLC, ...) doesn't count.
            _achievements.SetMusicActive(nowPlaying.IsLikelyAudioOnly);
            // The daily report's "tempo de mídia" is broader than Audiophile:
            // music and video both count here, it's just logged, never scored.
            _dailyReport.SetMediaActive(true);
        });
    }

    /// <summary>
    /// Composes and sends WATCHING's MSG plus updates the report's
    /// video-focus flag — shared by OnNowPlayingChanged (a real SMTC
    /// change) and _youTubeFocusTimer's tick (a plain tab switch, which
    /// raises no SMTC event of its own). SMTC alone only ever says "a
    /// browser is playing something" — YouTubeTabDetector is what tells
    /// YouTube apart from any other site, and whether that tab is the one
    /// actually in front of the user right now (see its own header
    /// comment).
    /// </summary>
    private void SendWatchingMessage(NowPlaying nowPlaying)
    {
        bool? youTubeFocused = YouTubeTabDetector.TryFindFocused();
        if (youTubeFocused != null)
        {
            _nowPlayingIsYouTube = true;
        }
        // Focused vs background still matters for the daily report's
        // video-time counter, but not for what Peemo shows — a single
        // "YouTube: <title>" either way, so switching tabs doesn't retype
        // the message.
        string message = _nowPlayingIsYouTube
            ? $"YouTube: {nowPlaying.Title}"
            : $"{nowPlaying.Artist} - {nowPlaying.Title}";
        _dailyReport.SetVideoFocused(youTubeFocused == true);

        if (message == _lastWatchingMessage)
        {
            return;
        }
        _lastWatchingMessage = message;
        _connection.SendCommand($"MSG {message}");
        MediaStatusText.Text = message;
    }

    private void StartYouTubeFocusTimer()
    {
        if (_youTubeFocusTimer != null)
        {
            return;
        }
        _youTubeFocusTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(3) };
        _youTubeFocusTimer.Tick += (_, _) =>
        {
            if (_lastNowPlaying is { IsLikelyAudioOnly: false } nowPlaying)
            {
                SendWatchingMessage(nowPlaying);
            }
        };
        _youTubeFocusTimer.Start();
    }

    private void StopYouTubeFocusTimer()
    {
        _youTubeFocusTimer?.Stop();
        _youTubeFocusTimer = null;
    }

    /// <summary>
    /// FACE MUSIC/WATCHING are "sticky" on Core — they hold until cleared,
    /// unlike most expressions which auto-revert after a few seconds. So
    /// when media stops (or the checkbox is unchecked) while one of them is
    /// showing, it has to be explicitly cleared or Brobot would be stuck
    /// dancing/watching forever. Sends FACE IDLE_MEDIA, not FACE NEUTRAL —
    /// NEUTRAL would stomp an unrelated AI message that happens to be
    /// showing at the same time (see PROTOCOL.md's FACE priority notes).
    /// IDLE_MEDIA rather than plain IDLE because Jogos and Mídia are two
    /// separate tiers on Core now: bare IDLE clears both, so stopping the
    /// music would also wipe a game that is still very much open.
    /// </summary>
    private void ClearMediaFaceIfActive()
    {
        if (!_mediaFaceActive)
        {
            return;
        }

        _connection.SendCommand("FACE IDLE_MEDIA");
        _connection.SendCommand("MSG");
        _mediaFaceActive = false;
        _lastWatchingMessage = null;
        _lastMediaFace = null;
    }

    /// <summary>Sends FACE MUSIC/WATCHING only when it differs from the one already showing — see _lastMediaFace.</summary>
    private void SendMediaFace(string face)
    {
        if (face == _lastMediaFace)
        {
            return;
        }
        _lastMediaFace = face;
        _connection.SendCommand($"FACE {face}");
    }

    private async void NotificationsCheckBox_CheckedChanged(object sender, RoutedEventArgs e)
    {
        if (NotificationsCheckBox.IsChecked == true)
        {
            _notificationMonitor = new NotificationMonitor();
            _notificationMonitor.NotificationReceived += OnPcNotificationReceived;
            try
            {
                bool granted = await _notificationMonitor.StartAsync();
                if (granted)
                {
                    NotificationsStatusText.Text = "Observando notificações...";
                }
                else
                {
                    _notificationMonitor.Dispose();
                    _notificationMonitor = null;
                    UncheckNotificationsWithoutClearingStatus("Permissão negada -- veja Configurações do Windows > Privacidade > Notificações");
                    return;
                }
            }
            catch (Exception ex)
            {
                _notificationMonitor?.Dispose();
                _notificationMonitor = null;
                LogAiEvent($"NotificationsCheckBox_CheckedChanged threw: {ex}");
                UncheckNotificationsWithoutClearingStatus($"Falha ao observar notificações: {ex.Message}");
                return;
            }

            // Separate from NotificationMonitor above -- Teams' own banner
            // never registers as a Windows toast, so UserNotificationListener
            // (what NotificationMonitor watches) has no visibility into it at
            // all; this is a second, independent capture path for that one
            // app specifically (see TeamsNotificationWatcher's own header
            // comment). Needs no permission of its own, so it can't fail the
            // same way the block above can -- best-effort by construction,
            // never blocks the checkbox from turning on.
            try
            {
                _teamsWatcher = new TeamsNotificationWatcher();
                _teamsWatcher.NotificationReceived += OnPcNotificationReceived;
                _teamsWatcher.Start();
            }
            catch (Exception ex)
            {
                LogAiEvent($"TeamsNotificationWatcher.Start threw: {ex}");
                _teamsWatcher?.Dispose();
                _teamsWatcher = null;
            }

            // A third, independent signal -- not a toast at all, but a call
            // itself actually being live (see LiveCallMonitor's own header
            // comment). One monitor per app it can detect this way; same
            // best-effort treatment as the watcher above: never blocks the
            // checkbox from turning on.
            foreach (LiveCallAppDefinition app in new[] { LiveCallApps.Teams, LiveCallApps.Edge, LiveCallApps.Chrome })
            {
                try
                {
                    var monitor = new LiveCallMonitor(app);
                    monitor.CallChanged += label => OnLiveCallChanged(app.Name, app.SourceLabel, label);
                    monitor.Start();
                    _liveCallMonitors.Add(monitor);
                }
                catch (Exception ex)
                {
                    LogAiEvent($"LiveCallMonitor.Start threw for {app.Name}: {ex}");
                }
            }
        }
        else
        {
            _notificationMonitor?.Dispose();
            _notificationMonitor = null;
            _teamsWatcher?.Dispose();
            _teamsWatcher = null;
            foreach (LiveCallMonitor monitor in _liveCallMonitors)
            {
                monitor.Dispose();
            }
            _liveCallMonitors.Clear();
            _activeCalls.Clear();
            ClearMeetingFaceIfActive();
            NotificationsStatusText.Text = string.Empty;
        }
    }

    /// <summary>
    /// A LiveCallMonitor raises this off its own DispatcherTimer tick, same
    /// thread as everything else here, but Dispatcher.Invoke is kept for the
    /// same "explicit rather than relying on it" reasoning every other
    /// handler in this file already follows. Sticky FACE MEETING + MSG, not
    /// a NOTIFY — the meeting is "now playing" for as long as the call
    /// lasts, the same treatment WindowsMediaMonitor already gives
    /// MUSIC/WATCHING, not a 10s interruption. label == null means that one
    /// app's call ended, mirroring OnNowPlayingChanged's own null case --
    /// but since more than one app can be mid-call at once, Peemo's screen
    /// only clears once _activeCalls is empty, not on the first one to end.
    /// </summary>
    private void OnLiveCallChanged(string appName, string sourceLabel, string? label)
    {
        Dispatcher.Invoke(() =>
        {
            if (label == null)
            {
                _activeCalls.Remove(appName);
            }
            else
            {
                _activeCalls[appName] = (sourceLabel, label);
            }

            bool wasInMeeting = _dailyReport.IsMeetingActive;
            _dailyReport.SetMeetingActive(_activeCalls.Count > 0);
            if (wasInMeeting && _activeCalls.Count == 0)
            {
                _lastMeetingEndedAt = DateTime.Now;
            }

            if (_activeCalls.Count > 0)
            {
                (string source, string title) = _activeCalls.Values.First();
                _connection.SendCommand("FACE MEETING");
                _connection.SendCommand($"MSG Em reunião no {source}: {title}");
                _meetingFaceActive = true;
            }
            else
            {
                ClearMeetingFaceIfActive();
            }
        });
    }

    /// <summary>
    /// FACE MEETING is Core's own sticky tier now (see Personality.h's Tier
    /// comment — split out of MEDIA specifically because sharing that slot
    /// with MUSIC/WATCHING meant a video starting mid-call silently
    /// replaced the meeting, reported directly) — it holds until explicitly
    /// cleared, unlike most expressions which auto-revert after a few
    /// seconds, so the call ending (or the checkbox being unchecked
    /// mid-call) has to explicitly send FACE IDLE_MEETING or Peemo would
    /// stay showing a meeting that's already over. IDLE_MEETING, not
    /// NEUTRAL or IDLE_MEDIA — NEUTRAL only clears the foreground/AI tier
    /// (same reasoning WindowsMediaMonitor's own ClearMediaFaceIfActive
    /// already documents), and IDLE_MEDIA now only clears MUSIC/WATCHING's
    /// own separate slot.
    /// </summary>
    private void ClearMeetingFaceIfActive()
    {
        if (!_meetingFaceActive)
        {
            return;
        }

        _connection.SendCommand("FACE IDLE_MEETING");
        _connection.SendCommand("MSG");
        _meetingFaceActive = false;
    }

    /// <summary>
    /// Sets NotificationsCheckBox back to unchecked after a failed Start,
    /// while keeping <paramref name="statusMessage"/> on screen. A plain
    /// `NotificationsCheckBox.IsChecked = false` would re-enter this same
    /// handler via its own Unchecked wiring (same Checked/Unchecked pair
    /// pointed at one method, same as MediaCheckBox/GameCheckBox) — that
    /// re-entrant call would take the `else` branch above and immediately
    /// overwrite the failure message with an empty string, which is exactly
    /// why it was showing as "nothing, or gone too fast to read" instead of
    /// the actual reason. Detaching the handler for the one synchronous
    /// assignment sidesteps that without touching the shared Checked/Unchecked
    /// wiring every other checkbox in this app still relies on.
    /// </summary>
    private void UncheckNotificationsWithoutClearingStatus(string statusMessage)
    {
        NotificationsCheckBox.Checked -= NotificationsCheckBox_CheckedChanged;
        NotificationsCheckBox.Unchecked -= NotificationsCheckBox_CheckedChanged;
        NotificationsCheckBox.IsChecked = false;
        NotificationsCheckBox.Checked += NotificationsCheckBox_CheckedChanged;
        NotificationsCheckBox.Unchecked += NotificationsCheckBox_CheckedChanged;
        NotificationsStatusText.Text = statusMessage;
    }

    /// <summary>
    /// NotificationMonitor/TeamsNotificationWatcher both raise this off a
    /// background thread, not the UI thread. Sent as NOTIFY, Core's
    /// top-priority tier (full screen, 10s, outranks even AI activity —
    /// see PROTOCOL.md), not a plain FACE/MSG: a Windows notification is
    /// itself an interruption on the PC, so showing it as anything less on
    /// Peemo would undersell what it is. READING is the expression — same
    /// "look over here" cue PermissionRequest's own NOTIFY already uses,
    /// and asking for attention isn't a failure, so not ERROR. One atomic
    /// NOTIFY line rather than a FACE+MSG pair for the same reason every
    /// other notification source in this app sends one: a two-command form
    /// could be caught half-applied by Core.
    ///
    /// NotificationClassifier picks the expression/text — email gets Core's
    /// own dedicated EMAIL notification (an envelope, see
    /// PROTOCOL.md/Face.cpp) rather than the generic READING every other
    /// source still gets, so the category is visible on the icon itself
    /// rather than something the viewer has to read out of the text. The
    /// text drops the "Você recebeu um email:" framing that phrase would
    /// otherwise need — once the icon already says "this is mail",
    /// restating it in the message would be the same redundancy
    /// COFFEE/WEATHER's own alert text already avoids (neither says "isto
    /// é uma pausa"/"isto é clima" either).
    ///
    /// Meeting (an Outlook calendar reminder, not a new email — see
    /// NotificationClassifier's own header comment for how the two are
    /// told apart) gets its own MEETING notification too, a video-camera
    /// icon (see PROTOCOL.md/Face.cpp) modeled on a reference glyph the
    /// feature was asked for with. Text is "Meet: &lt;título&gt;
    /// &lt;hora&gt;" — no "às", tried once and dropped per direct feedback.
    /// </summary>
    private void OnPcNotificationReceived(PcNotification notification)
    {
        Dispatcher.Invoke(() =>
        {
            string expression = "READING";
            string text = $"{notification.AppName}: {notification.Text}";

            switch (NotificationClassifier.Classify(notification))
            {
                case NotificationCategory.Email:
                    expression = "EMAIL";
                    // Title is the toast's first line, which for a
                    // new-mail notification is the *sender's name*, not
                    // the subject -- Subtitle (the second line) is the
                    // actual subject. Both together ("Fulano - Assunto")
                    // reads better than either alone: sender-only (the
                    // original version) lost the subject entirely;
                    // subject-only loses who it's from.
                    text = notification.Subtitle != null
                        ? $"{notification.Title} - {notification.Subtitle}"
                        : notification.Title ?? notification.Text;
                    break;
                case NotificationCategory.Meeting:
                    expression = "MEETING";
                    string title = notification.Title ?? notification.Text;
                    string? time = NotificationClassifier.ExtractMeetingTime(notification);
                    text = time != null ? $"Meet: {title} {time}" : $"Meet: {title}";

                    // AgendaTracker's own countdown ladder (see its class
                    // header) is independent of the NOTIFY sent below --
                    // it fires later, keyed off wall-clock time, not off
                    // this toast arriving.
                    DateTime? when = NotificationClassifier.ExtractMeetingDateTime(notification);
                    if (when != null)
                    {
                        _agendaTracker.Add(title, when.Value);
                    }
                    break;
            }

            NotificationsStatusText.Text = $"{notification.AppName}: {notification.Text}";
            SendNotification($"NOTIFY {expression} {text}");
        });
    }

    private void ResourceAlertCheckBox_CheckedChanged(object sender, RoutedEventArgs e) => RefreshResourceAlertMonitor();

    /// <summary>Starts/stops ResourceAlertMonitor to match "checkbox on and no game running" — see _resourceAlertMonitor.</summary>
    private void RefreshResourceAlertMonitor()
    {
        bool shouldRun = ResourceAlertCheckBox.IsChecked == true && !_gameRunning;
        if (shouldRun && _resourceAlertMonitor == null)
        {
            _resourceAlertMonitor = new ResourceAlertMonitor();
            _resourceAlertMonitor.Sampled += OnResourceSampled;
            _resourceAlertMonitor.AlertRaised += OnResourceAlert;
            _resourceAlertMonitor.Start();
            ResourceAlertStatusText.Text = "Monitorando...";
        }
        else if (!shouldRun && _resourceAlertMonitor != null)
        {
            _resourceAlertMonitor.Sampled -= OnResourceSampled;
            _resourceAlertMonitor.AlertRaised -= OnResourceAlert;
            _resourceAlertMonitor.Dispose();
            _resourceAlertMonitor = null;
        }

        if (!shouldRun)
        {
            ResourceAlertStatusText.Text = ResourceAlertCheckBox.IsChecked == true
                ? "Pausado: jogo em execução"
                : string.Empty;
        }
    }

    private void OnResourceSampled(int? cpu, int? ram)
    {
        // ResourceAlertMonitor samples on a thread-pool timer.
        Dispatcher.BeginInvoke(() =>
        {
            if (_resourceAlertMonitor == null)
            {
                return; // stopped while this was queued
            }
            static string Fmt(int? v) => v is { } p ? $"{p}%" : "--";
            ResourceAlertStatusText.Text = $"CPU {Fmt(cpu)} · RAM {Fmt(ram)}";
        });
    }

    /// <summary>
    /// One atomic NOTIFY, same reasoning as SendBreakReminder — a machine
    /// about to choke is worth interrupting for. SWEATING (worried eyes +
    /// sliding sweat drop, see PROTOCOL.md) was added to Core for exactly
    /// this — ANGRY fell through to the notification screen's plain
    /// neutral-eyes fallback, which didn't read as an alert at all.
    /// </summary>
    private void OnResourceAlert(ResourceKind kind, int percent)
    {
        Dispatcher.BeginInvoke(() =>
        {
            if (_resourceAlertMonitor == null)
            {
                return;
            }
            string message = kind == ResourceKind.Cpu
                ? AlertMessages.ForCpu(percent)
                : AlertMessages.ForRam(percent);
            SendNotification($"NOTIFY SWEATING {message}");
            ResourceAlertStatusText.Text = $"Último alerta ({DateTime.Now:HH:mm}): {message}";
        });
    }

    private void GameCheckBox_CheckedChanged(object sender, RoutedEventArgs e)
    {
        if (GameCheckBox.IsChecked == true)
        {
            // FACE PLAYING is sticky on Core, and this app has no way to ask
            // Core what it's currently showing — a freshly started monitor
            // only knows about changes *it* detects from here on, so if a
            // previous session left Core stuck (e.g. crashed mid-detection),
            // nothing would ever notice it needs clearing. Force a known
            // baseline every time monitoring starts, rather than trusting
            // in-memory state that resets on every launch. FACE IDLE_GAME,
            // not FACE NEUTRAL — this is resetting *this* app's own game
            // expression, and must not clear an unrelated AI message that
            // happens to be showing (see PROTOCOL.md's FACE priority notes),
            // nor the media tier, which is now separate from this one.
            _connection.SendCommand("FACE IDLE_GAME");
            _connection.SendCommand("MSG");
            _gameFaceActive = false;

            _gameMonitor = new GameMonitor();
            _gameMonitor.GameChanged += OnGameChanged;
            _gameMonitor.StatusChanged += OnGameStatusChanged;
            _gameMonitor.Start();
            GameStatusText.Text = "Carregando catálogo de jogos...";
        }
        else
        {
            _gameMonitor?.Dispose();
            _gameMonitor = null;
            GameStatusText.Text = string.Empty;
            ClearGameFaceIfActive();
            _achievements.SetGameActive(false);
            _dailyReport.SetGameActive(null);
            _gameRunning = false;
            RefreshResourceAlertMonitor();
        }
    }

    private void OnGameChanged(string? game)
    {
        // GameMonitor raises this off its own polling loop, not the UI thread.
        Dispatcher.Invoke(() =>
        {
            _achievements.SetGameActive(game != null);
            _dailyReport.SetGameActive(game);
            if (game == null && _currentGameName != null)
            {
                _lastGameName = _currentGameName;
                _lastGameEndedAt = DateTime.Now;
            }
            _currentGameName = game;
            _gameRunning = game != null;
            RefreshResourceAlertMonitor();

            if (game == null)
            {
                GameStatusText.Text = "Nenhum jogo detectado";
                ClearGameFaceIfActive();
                return;
            }

            GameStatusText.Text = $"Jogando {game}";
            _connection.SendCommand("FACE PLAYING");
            _connection.SendCommand($"MSG Jogando {game}");
            _gameFaceActive = true;
            StartStatsMonitor();
        });
    }

    private void OnGameStatusChanged(string status)
    {
        // GameMonitor raises this off its own polling loop, not the UI thread.
        Dispatcher.Invoke(() => GameStatusText.Text = status);
    }

    /// <summary>
    /// FACE PLAYING is sticky on Core, same as MUSIC/WATCHING — if the game
    /// closes (or the checkbox is unchecked) while it's showing, it has to be
    /// explicitly cleared or Brobot would be stuck "playing" forever. Sends
    /// FACE IDLE_GAME, not FACE NEUTRAL and not bare IDLE — see
    /// ClearMediaFaceIfActive's comment for both halves of that.
    /// </summary>
    private void ClearGameFaceIfActive()
    {
        if (!_gameFaceActive)
        {
            return;
        }

        _connection.SendCommand("FACE IDLE_GAME");
        _connection.SendCommand("MSG");
        _gameFaceActive = false;
        StopStatsMonitor();
    }

    private void StartStatsMonitor()
    {
        if (_statsMonitor != null)
        {
            return;
        }

        _statsMonitor = new SystemStatsMonitor();
        _statsMonitor.StatsUpdated += OnStatsUpdated;
        _statsMonitor.Start();
    }

    private void StopStatsMonitor()
    {
        if (_statsMonitor == null)
        {
            return;
        }

        _statsMonitor.StatsUpdated -= OnStatsUpdated;
        _statsMonitor.Dispose();
        _statsMonitor = null;

        // STATS is persistent on Core, exactly like WEATHER/TIME — nothing
        // times it out — so leaving without clearing would freeze the last
        // reading on screen forever (see PROTOCOL.md).
        _connection.SendCommand("STATS");
    }

    private void OnStatsUpdated(SystemStatsReading reading)
    {
        // SystemStatsMonitor raises this from a thread-pool timer, not the UI thread.
        Dispatcher.Invoke(() =>
        {
            // -1 for anything with no source, which Core renders as "--"
            // rather than as a zero nobody should believe (see Face.h).
            static int Field(int? value) => value ?? -1;

            _connection.SendCommand(
                $"STATS {Field(reading.CpuLoadPercent)} {Field(reading.CpuTempC)} " +
                $"{Field(reading.GpuLoadPercent)} {Field(reading.GpuTempC)} {Field(reading.RamLoadPercent)} " +
                $"{Field(reading.Fps)}");
        });
    }

    /// <summary>
    /// "JOGAR" (Pong): greets, waits 5s (see PongStartTimer_Tick), then hands
    /// the round over to Core. Both play buttons are disabled for the whole
    /// cycle — greeting, wait, and round — so a second click can't stack a
    /// duplicate PONG START, and Batalha RPG can't be started underneath it
    /// (Core only ever runs one exclusive mode at a time, see
    /// Protocol::dispatch); StopPongGame re-enables both once the round
    /// is over, however that happens.
    /// </summary>
    private void PlayPongButton_Click(object sender, RoutedEventArgs e)
    {
        PlayPongButton.IsEnabled = false;
        PlayRpgButton.IsEnabled = false;
        PlayGbaButton.IsEnabled = false;
        PongPickerStatusText.Text = "Chamando você pra jogar...";

        // FACE HAPPY first, same as every other "genuinely good news" moment
        // in this app (see SessionStart's greeting) — a bare MSG with no
        // preceding FACE would route by Core's _lastCommandTier instead of
        // landing predictably in the foreground.
        _connection.SendCommand("FACE HAPPY");
        _connection.SendCommand("MSG Vamos jogar um pouco?");

        _pongStartTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(5) };
        _pongStartTimer.Tick += PongStartTimer_Tick;
        _pongStartTimer.Start();
    }

    private void PongStartTimer_Tick(object? sender, EventArgs e)
    {
        _pongStartTimer!.Stop();
        _pongStartTimer = null;

        _connection.SendCommand("PONG START");

        // Installed only now, not on the button click — the 5s greeting
        // window has no game running yet, so there's nothing for the arrows
        // to control and no round for Escape to stop.
        _pongHook = new GlobalKeyboardHook();
        _pongHook.LeftArrowChanged += down => _connection.SendCommand($"PONG KEY LEFT {(down ? "DOWN" : "UP")}");
        _pongHook.RightArrowChanged += down => _connection.SendCommand($"PONG KEY RIGHT {(down ? "DOWN" : "UP")}");
        _pongHook.EscapePressed += OnPongEscapePressed;
        _pongHook.Install();

        PongPickerStatusText.Text = "Jogando! Use as setinhas para mover a raquete, ESC para sair.";
    }

    /// <summary>
    /// The only path that has to tell Core to stop — every other way a round
    /// ends (missing the ball) Core already knows on its own and reports
    /// back via PONG OVER (see OnFrameReceived).
    /// </summary>
    private void OnPongEscapePressed()
    {
        _connection.SendCommand("PONG STOP");
        StopPongGame("Você saiu do jogo.");
    }

    /// <summary>
    /// Idempotent cleanup, same shape as ClearGameFaceIfActive/
    /// ClearMediaFaceIfActive — safe to call from Escape, from a PONG OVER
    /// Core sent back on its own, from PARAR, or from app shutdown,
    /// whichever gets here first. Deliberately does not itself send
    /// PONG STOP: the caller decides whether Core still needs telling.
    /// <paramref name="statusText"/> lands directly on Pong's own status line
    /// (Mini Games is a permanent tab now, not a page that's about to
    /// disappear, so there's nowhere else for it to need to survive to).
    /// </summary>
    private void StopPongGame(string statusText)
    {
        _pongStartTimer?.Stop();
        _pongStartTimer = null;

        _pongHook?.Dispose();
        _pongHook = null;

        PlayPongButton.IsEnabled = true;
        PlayRpgButton.IsEnabled = true;
        PlayGbaButton.IsEnabled = GbaRomComboBox.SelectedItem is not null;
        PongPickerStatusText.Text = statusText;
    }

    /// <summary>
    /// "BATALHAR": structurally identical to PlayPongButton_Click — greets,
    /// waits 5s, hands the battle over to Core. See that method's comment for
    /// why both play buttons are disabled here too; a third minigame would
    /// be the point to pull this and Pong's copy into one shared helper, but
    /// with only two, copying the shape is simpler than generalizing it
    /// (same call CLAUDE.md already makes for ClearGameFaceIfActive/
    /// ClearMediaFaceIfActive).
    /// </summary>
    private void PlayRpgButton_Click(object sender, RoutedEventArgs e)
    {
        PlayPongButton.IsEnabled = false;
        PlayRpgButton.IsEnabled = false;
        PlayGbaButton.IsEnabled = false;
        RpgPickerStatusText.Text = "Preparando os inimigos...";

        _connection.SendCommand("FACE HAPPY");
        _connection.SendCommand("MSG Hora de batalhar!");

        _rpgStartTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(5) };
        _rpgStartTimer.Tick += RpgStartTimer_Tick;
        _rpgStartTimer.Start();
    }

    private void RpgStartTimer_Tick(object? sender, EventArgs e)
    {
        _rpgStartTimer!.Stop();
        _rpgStartTimer = null;

        _connection.SendCommand("RPG START");

        // Only LEFT/RIGHT fire on the down-edge here (see GlobalKeyboardHook)
        // — RPG's menu cursor moves one step per press, not "hold to glide"
        // like the Pong paddle, so the release edge is simply ignored.
        _rpgHook = new GlobalKeyboardHook();
        _rpgHook.LeftArrowChanged += down => { if (down) _connection.SendCommand("RPG LEFT"); };
        _rpgHook.RightArrowChanged += down => { if (down) _connection.SendCommand("RPG RIGHT"); };
        _rpgHook.EnterPressed += () => _connection.SendCommand("RPG CONFIRM");
        _rpgHook.EscapePressed += OnRpgEscapePressed;
        _rpgHook.Install();

        RpgPickerStatusText.Text = "Batalhando! Setinhas + Enter escolhem, ESC sai.";
    }

    /// <summary>Mirrors OnPongEscapePressed — see that method's comment.</summary>
    private void OnRpgEscapePressed()
    {
        _connection.SendCommand("RPG STOP");
        StopRpgBattle("Você saiu da batalha.");
    }

    /// <summary>Mirrors StopPongGame — see that method's comment.</summary>
    private void StopRpgBattle(string statusText)
    {
        _rpgStartTimer?.Stop();
        _rpgStartTimer = null;

        _rpgHook?.Dispose();
        _rpgHook = null;

        PlayPongButton.IsEnabled = true;
        PlayRpgButton.IsEnabled = true;
        PlayGbaButton.IsEnabled = GbaRomComboBox.SelectedItem is not null;
        RpgPickerStatusText.Text = statusText;
    }

    /// <summary>
    /// "PARAR": always visible on the Mini Games tab, for whenever the user
    /// gives up — whether they're still waiting out a greeting's 5s
    /// countdown or a round/battle is already in progress (nothing picked
    /// yet is simply a no-op, both hooks/timers already null). Only an
    /// active round/battle has anything to actually tell Core; the countdown
    /// case never got as far as a PONG/RPG START, so there's nothing for
    /// Core to stop.
    /// </summary>
    private void StopGameButton_Click(object sender, RoutedEventArgs e)
    {
        if (_pongHook != null)
        {
            _connection.SendCommand("PONG STOP");
            StopPongGame("Você saiu do jogo.");
            return;
        }

        if (_rpgHook != null)
        {
            _connection.SendCommand("RPG STOP");
            StopRpgBattle("Você saiu da batalha.");
            return;
        }

        if (_gbaHook != null || _gbaLiveSession?.IsRunning == true)
        {
            StopGbaSession("Você saiu do jogo.");
            return;
        }

        _pongStartTimer?.Stop();
        _pongStartTimer = null;
        _rpgStartTimer?.Stop();
        _rpgStartTimer = null;
        PlayPongButton.IsEnabled = true;
        PlayRpgButton.IsEnabled = true;
        PlayGbaButton.IsEnabled = GbaRomComboBox.SelectedItem is not null;
    }

    /// <summary>
    /// "Iniciar stream" (Modo teste, GBA Phase 0): sends STREAM START, then
    /// drives the synthetic pattern loop. See the class-level GBA field
    /// comments for the overall shape.
    /// </summary>
    private void TesteGbaStreamStart_Click(object sender, RoutedEventArgs e)
    {
        if (_gbaStreamRunning)
        {
            return;
        }

        if (_gbaLiveSession?.IsRunning == true)
        {
            ShowTestStatus("Já tem uma transmissão de GBA rodando.");
            return;
        }

        if (!_connection.IsConnected)
        {
            ShowTestStatus("Sem conexão com o Peemo.");
            return;
        }

        _gbaStreamRunning = true;
        _gbaTick = 0;
        _gbaSeq = 0;
        _gbaAwaitingAck = false;
        _gbaPrevScanBarRow = -1;
        _gbaFullFrameCount = 0;
        _gbaFullFrameRttTotalMs = 0;
        _gbaPartialFrameCount = 0;
        _gbaPartialFrameRttTotalMs = 0;
        _gbaStreamStartedAt = DateTime.UtcNow;

        LogAiEvent($"[stream-teste] START via {(_connection.IsSerialConnected ? "USB " + _usbPortName : "WiFi")}");
        _connection.SendCommand("STREAM START");

        // The timer just offers a tick; one-frame-in-flight pacing
        // (GbaStreamTimer_Tick skipping ticks while _gbaAwaitingAck) is what
        // actually caps the effective rate to whatever the link/firmware
        // keeps up with — this interval is a ceiling, not the measurement.
        _gbaStreamTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(25) };
        _gbaStreamTimer.Tick += GbaStreamTimer_Tick;
        _gbaStreamTimer.Start();

        GbaStreamStatusText.Text = "Transmitindo...";
        TesteGbaStreamStartButton.IsEnabled = false;
        TesteGbaStreamStopButton.IsEnabled = true;
    }

    private void TesteGbaStreamStop_Click(object sender, RoutedEventArgs e)
    {
        StopGbaStreamTest("Parado.");
    }

    private void StopGbaStreamTest(string statusSuffix)
    {
        if (!_gbaStreamRunning)
        {
            return;
        }

        _gbaStreamRunning = false;
        _gbaStreamTimer?.Stop();
        _gbaStreamTimer = null;
        LogAiEvent($"[stream-teste] STOP ({statusSuffix}) enviados={_gbaSeq} acks={_gbaFullFrameCount + _gbaPartialFrameCount}");
        _connection.SendCommand("STREAM STOP");

        TesteGbaStreamStartButton.IsEnabled = true;
        TesteGbaStreamStopButton.IsEnabled = false;
        GbaStreamStatusText.Text = $"{GbaStreamStatusText.Text} {statusSuffix}";
    }

    private void GbaStreamTimer_Tick(object? sender, EventArgs e)
    {
        if (_gbaAwaitingAck)
        {
            // Core abandons a stalled FRAME and never acks it (see
            // Protocol::poll), so without a deadline one lost frame would
            // freeze the whole test on "waiting" forever.
            if ((DateTime.UtcNow - _gbaFrameSentAt).TotalMilliseconds < GbaAckTimeoutMs)
            {
                return;
            }
            LogAiEvent($"[stream-teste] SEM ACK do frame {_gbaSeq} em {GbaAckTimeoutMs}ms — seguindo em frente");
            _gbaAwaitingAck = false;
        }

        if (!_connection.IsConnected)
        {
            StopGbaStreamTest("Conexão perdida.");
            return;
        }

        _gbaTick++;
        bool fullFrame = (_gbaTick % GbaFullFrameEveryNTicks) == 0;
        _gbaScanBarRow = (_gbaTick * 3) % GbaCanvasHeight;

        var touchedRows = new List<int>();
        if (fullFrame)
        {
            for (int y = 0; y < GbaCanvasHeight; y++)
            {
                touchedRows.Add(y);
            }
        }
        else
        {
            // Only the scan bar's current band and the band it just
            // vacated actually changed since the last tick — a real GBA
            // frame changes in patches the same way (see specs/sender-gba.md),
            // which is exactly the case Phase 0 needs to measure.
            var touched = new SortedSet<int>();
            for (int i = 0; i < GbaScanBarHeight; i++)
            {
                touched.Add((_gbaScanBarRow + i) % GbaCanvasHeight);
                if (_gbaPrevScanBarRow >= 0)
                {
                    touched.Add((_gbaPrevScanBarRow + i) % GbaCanvasHeight);
                }
            }
            touchedRows.AddRange(touched);
        }
        _gbaPrevScanBarRow = _gbaScanBarRow;

        byte[] payload = new byte[touchedRows.Count * StreamRowRecordBytes];
        int offset = 0;
        foreach (int row in touchedRows)
        {
            // [row][encoding 0 = raw][payload length, 16-bit big-endian] —
            // the row header PROTOCOL.md's STREAM/FRAME section describes.
            payload[offset++] = (byte)row;
            payload[offset++] = 0;
            payload[offset++] = (byte)(StreamRowPayloadBytes >> 8);
            payload[offset++] = (byte)(StreamRowPayloadBytes & 0xFF);
            offset = WriteGbaRowPixels(row, payload, offset);
        }

        _gbaSeq++;
        byte[] header = System.Text.Encoding.ASCII.GetBytes($"FRAME {_gbaSeq} {payload.Length}\n");
        byte[] framed = new byte[header.Length + payload.Length];
        Buffer.BlockCopy(header, 0, framed, 0, header.Length);
        Buffer.BlockCopy(payload, 0, framed, header.Length, payload.Length);

        _gbaFrameWasFull = fullFrame;
        _gbaAwaitingAck = true;
        _gbaFrameSentAt = DateTime.UtcNow;
        if (_gbaSeq <= 5 || _gbaSeq % 50 == 0)
        {
            LogAiEvent($"[stream-teste] envia frame {_gbaSeq} ({(fullFrame ? "cheio" : "parcial")}, {touchedRows.Count} linhas, {framed.Length} bytes)");
        }
        _connection.SendRawBytes(framed);
    }

    private const double GbaAckTimeoutMs = 1500;

    // A row record on the wire is [row][encoding][length, 16-bit BE][payload]
    // (raw here: 160 RGB565 pixels, big-endian) — see PROTOCOL.md's
    // STREAM/FRAME section. Kept here rather than in
    // Config.h-style shared constants since this is Sender-only test code;
    // the real GbaFrameSender (Phase 3+) is what will own this shape on the
    // PC side for good.
    private const int StreamRowPayloadBytes = GbaCanvasWidth * 2;
    private const int StreamRowRecordBytes = StreamRowPayloadBytes + 4;

    /// <summary>
    /// Writes one row's 160 RGB565 pixels (big-endian, see PROTOCOL.md) into
    /// <paramref name="dest"/> starting at <paramref name="offset"/> and
    /// returns the offset just past them. Static gradient background, with
    /// the moving scan bar (see GbaStreamTimer_Tick) drawn solid white over
    /// whichever rows it currently occupies.
    /// </summary>
    private static int WriteGbaRowPixels(int row, byte[] dest, int offset)
    {
        for (int x = 0; x < GbaCanvasWidth; x++)
        {
            int r = x * 31 / GbaCanvasWidth;
            int g = row * 63 / GbaCanvasHeight;
            int b = 31 - r;
            ushort pixel = (ushort)((r << 11) | (g << 5) | b);
            dest[offset++] = (byte)(pixel >> 8);
            dest[offset++] = (byte)(pixel & 0xFF);
        }
        return offset;
    }

    private void UpdateGbaStreamStats()
    {
        int totalFrames = _gbaFullFrameCount + _gbaPartialFrameCount;
        double elapsedS = (DateTime.UtcNow - _gbaStreamStartedAt).TotalSeconds;
        double fps = elapsedS > 0 ? totalFrames / elapsedS : 0;
        double avgFullRtt = _gbaFullFrameCount > 0 ? _gbaFullFrameRttTotalMs / _gbaFullFrameCount : 0;
        double avgPartialRtt = _gbaPartialFrameCount > 0 ? _gbaPartialFrameRttTotalMs / _gbaPartialFrameCount : 0;
        GbaStreamStatusText.Text =
            $"{fps:F1} fps ({totalFrames} frames) — RTT cheio {avgFullRtt:F0}ms ({_gbaFullFrameCount}), " +
            $"parcial {avgPartialRtt:F0}ms ({_gbaPartialFrameCount})";
    }

    /// <summary>
    /// "Rodar ROM" (Modo teste, GBA Fase 1): loads the mGBA libretro core
    /// and a hardcoded ROM, runs a few seconds of emulated time headless,
    /// and dumps the last frame as a PNG — proves the P/Invoke layer in
    /// Gba/LibretroCore.cs actually produces real video before any of the
    /// real frame pipeline (scale/diff/send to Peemo) gets built on top of
    /// it. Throwaway verification, not the real feature — see
    /// specs/sender-gba.md's Phase 1.
    /// </summary>
    private void TesteGbaRom_Click(object sender, RoutedEventArgs e)
    {
        TesteGbaRomButton.IsEnabled = false;
        GbaRomStatusText.Text = "Carregando...";

        string appData = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        string gbaDir = Path.Combine(appData, "Brobot", "gba");
        string corePath = CorePaths.Mgba;
        // Hardcoded to the one ROM path given for this Phase 1 check — the
        // real "pick a ROM" UI is Phase 4 (see specs/sender-gba.md).
        const string romPath = @"C:\Users\Gabriel\Downloads\Pokemon_ FireRed Version\Pokemon - FireRed Version (USA, Europe) (Rev 1).gba";
        string outPath = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Desktop), "peemo-gba-teste.png");

        Task.Run(() =>
        {
            try
            {
                byte[]? lastFramePixels = null;
                LibretroCore.PixelFormat lastFormat = LibretroCore.PixelFormat.Rgb1555;
                int lastWidth = 0;
                int lastHeight = 0;

                using var core = new LibretroCore(corePath, gbaDir);
                core.FrameReady += (format, width, height, pixels) =>
                {
                    lastFramePixels = pixels;
                    lastFormat = format;
                    lastWidth = width;
                    lastHeight = height;
                };

                if (!core.LoadGame(romPath))
                {
                    Dispatcher.Invoke(() => FinishGbaRomTest("Falha ao carregar a ROM."));
                    return;
                }

                const int frameCount = 300; // ~5s de jogo a 60fps
                var stopwatch = Stopwatch.StartNew();
                for (int i = 0; i < frameCount; i++)
                {
                    core.Run();
                }
                stopwatch.Stop();

                if (lastFramePixels == null)
                {
                    Dispatcher.Invoke(() => FinishGbaRomTest("Rodou, mas nenhum frame de vídeo chegou."));
                    return;
                }

                SaveGbaFramePng(lastFormat, lastWidth, lastHeight, lastFramePixels, outPath);

                double emulatedFps = frameCount / stopwatch.Elapsed.TotalSeconds;
                Dispatcher.Invoke(() => FinishGbaRomTest(
                    $"OK! {frameCount} frames em {stopwatch.ElapsedMilliseconds}ms ({emulatedFps:F0} fps de emulação). Print em {outPath}"));
            }
            catch (Exception ex)
            {
                Dispatcher.Invoke(() => FinishGbaRomTest($"Erro: {ex.Message}"));
            }
        });
    }

    private void FinishGbaRomTest(string status)
    {
        GbaRomStatusText.Text = status;
        TesteGbaRomButton.IsEnabled = true;
    }

    /// <summary>
    /// The three retro_pixel_format values map onto WPF built-in pixel
    /// formats with an identical bit layout each (verified against
    /// libretro.h and the WPF PixelFormats docs) — no manual channel
    /// shuffling needed, just picking the matching one.
    /// </summary>
    private static void SaveGbaFramePng(LibretroCore.PixelFormat format, int width, int height, byte[] pixels, string path)
    {
        PixelFormat wpfFormat = format switch
        {
            LibretroCore.PixelFormat.Xrgb8888 => PixelFormats.Bgr32,
            LibretroCore.PixelFormat.Rgb565 => PixelFormats.Bgr565,
            _ => PixelFormats.Bgr555,
        };
        int bytesPerPixel = format == LibretroCore.PixelFormat.Xrgb8888 ? 4 : 2;
        int stride = width * bytesPerPixel;

        BitmapSource bitmap = BitmapSource.Create(width, height, 96, 96, wpfFormat, null, pixels, stride);

        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(bitmap));
        using var fileStream = new FileStream(path, FileMode.Create, FileAccess.Write);
        encoder.Save(fileStream);
    }

    /// <summary>
    /// "Transmitir" (Modo teste, GBA Fases 2/3): loads the same hardcoded
    /// ROM but runs it continuously on a GbaSession, streaming real video
    /// to Peemo instead of dumping one screenshot. See GbaSession.cs for
    /// the pacing/diff/send shape.
    /// </summary>
    private void TesteGbaLiveStart_Click(object sender, RoutedEventArgs e)
    {
        if (_gbaLiveSession?.IsRunning == true)
        {
            return;
        }

        if (_gbaStreamRunning)
        {
            GbaLiveStatusText.Text = "Já tem o teste de padrão sintético rodando.";
            return;
        }

        if (!_connection.IsConnected)
        {
            GbaLiveStatusText.Text = "Sem conexão com o Peemo.";
            return;
        }

        string appData = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        string gbaDir = Path.Combine(appData, "Brobot", "gba");
        string corePath = CorePaths.Mgba;
        const string romPath = @"C:\Users\Gabriel\Downloads\Pokemon_ FireRed Version\Pokemon - FireRed Version (USA, Europe) (Rev 1).gba";

        _gbaLiveSession = new GbaSession(_connection, corePath, gbaDir, romPath);
        _gbaLiveSession.StatusChanged += status => { LogAiEvent($"[gba] {status}"); Dispatcher.Invoke(() => GbaLiveStatusText.Text = status); };
        _gbaLiveSession.Start();

        TesteGbaLiveStartButton.IsEnabled = false;
        TesteGbaLiveStopButton.IsEnabled = true;
        GbaLiveStatusText.Text = "Iniciando...";
    }

    private void TesteGbaLiveStop_Click(object sender, RoutedEventArgs e)
    {
        StopGbaSession("Parado.");
    }

    /// <summary>
    /// Shared teardown for both GBA entry points (the Modo teste "Transmitir"
    /// harness and the real Mini Games card below) — they share one
    /// GbaSession instance (only one can ever run at a time, see
    /// PlayGbaButton_Click/TesteGbaLiveStart_Click's mutual guards), so
    /// stopping always resets both surfaces' buttons/status regardless of
    /// which one started it.
    /// </summary>
    private void StopGbaSession(string status)
    {
        _gbaHook?.Dispose();
        _gbaHook = null;

        if (_gbaLiveSession is not null)
        {
            _gbaLiveSession.Stop();
            _gbaLiveSession = null;
        }

        TesteGbaLiveStartButton.IsEnabled = true;
        TesteGbaLiveStopButton.IsEnabled = false;
        GbaLiveStatusText.Text = status;

        PlayGbaButton.IsEnabled = GbaRomComboBox.SelectedItem is not null;
        GbaSaveStateButton.IsEnabled = false;
        GbaLoadStateButton.IsEnabled = false;
        PlayPongButton.IsEnabled = true;
        PlayRpgButton.IsEnabled = true;
        GbaPickerStatusText.Text = status;
    }

    /// <summary>Populates the Mini Games GBA card's dropdown from SenderSettings.GbaRecentRoms, most-recent-first, and selects the top one if any.</summary>
    private void LoadGbaRomList(List<string> recentRoms)
    {
        var entries = recentRoms.Select(path => new GbaRomEntry(path)).ToList();
        GbaRomComboBox.ItemsSource = entries;
        GbaRomComboBox.SelectedItem = entries.FirstOrDefault();
    }

    private void GbaRomComboBox_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        GbaControlsText.Text = GbaRomComboBox.SelectedItem is GbaRomEntry selected && ConsoleProfile.ForRom(selected.FullPath) is { } console
            ? console.ControlsHelp
            : "GBA e SNES: setinhas movem, Enter=Start, Backspace=Select — escolha uma ROM para ver as teclas";
        bool gameActive = _gbaLiveSession?.IsRunning == true || _pongHook != null || _rpgHook != null;
        PlayGbaButton.IsEnabled = !gameActive && GbaRomComboBox.SelectedItem is not null;
    }

    /// <summary>
    /// "Escolher ROM...": a standard file picker filtered to .gba files.
    /// The picked path is remembered immediately (not gated behind "Salvar
    /// configurações" — see SenderSettings.GbaRecentRoms), moved to the
    /// front if it was already in the list, and capped the same way
    /// WifiSetup.cpp's rememberNetwork caps saved WiFi networks on the
    /// firmware side — same "most-recent-first, bounded" shape, just the PC
    /// side's own copy of it.
    /// </summary>
    private void GbaChooseRomButton_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new Microsoft.Win32.OpenFileDialog
        {
            Title = "Escolher ROM (Game Boy Advance ou Super Nintendo)",
            Filter = ConsoleProfile.FileDialogFilter(),
        };
        if (dialog.ShowDialog(this) != true)
        {
            return;
        }

        SenderSettings settings = SenderSettings.Load();
        settings.GbaRecentRoms.RemoveAll(p => string.Equals(p, dialog.FileName, StringComparison.OrdinalIgnoreCase));
        settings.GbaRecentRoms.Insert(0, dialog.FileName);
        const int maxRecentRoms = 8;
        if (settings.GbaRecentRoms.Count > maxRecentRoms)
        {
            settings.GbaRecentRoms.RemoveRange(maxRecentRoms, settings.GbaRecentRoms.Count - maxRecentRoms);
        }
        settings.Save();

        LoadGbaRomList(settings.GbaRecentRoms);
    }

    /// <summary>
    /// "JOGAR" (GBA): unlike Pong/RPG there's no greeting/countdown ritual —
    /// starts immediately. Installs a keyboard hook that both drives the
    /// emulator (the console's ConsoleProfile.KeyMap) and swallows every key it maps, so gameplay
    /// doesn't also leak into whatever window is behind Peemo's — see
    /// GlobalKeyboardHook's suppressedVirtualKeys.
    /// </summary>
    private void PlayGbaButton_Click(object sender, RoutedEventArgs e)
    {
        if (GbaRomComboBox.SelectedItem is not GbaRomEntry rom)
        {
            return;
        }

        if (_gbaLiveSession?.IsRunning == true)
        {
            GbaPickerStatusText.Text = "Já tem um GBA rodando.";
            return;
        }

        if (!_connection.IsConnected)
        {
            GbaPickerStatusText.Text = "Sem conexão com o Peemo.";
            return;
        }

        // The ROM's extension picks the console — and with it the core and the
        // key map. Anything unrecognized never reaches a core.
        if (ConsoleProfile.ForRom(rom.FullPath) is not { } profile)
        {
            GbaPickerStatusText.Text = "Formato de ROM não suportado (use .gba, .sfc ou .smc).";
            return;
        }
        if (!File.Exists(profile.CorePath))
        {
            GbaPickerStatusText.Text = $"Emulador de {profile.Name} não encontrado ({Path.GetFileName(profile.CorePath)}).";
            return;
        }

        string appData = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        string gbaDir = Path.Combine(appData, "Brobot", "gba");

        _gbaLiveSession = new GbaSession(_connection, profile.CorePath, gbaDir, rom.FullPath);
        _gbaLiveSession.StatusChanged += status => { LogAiEvent($"[gba] {status}"); Dispatcher.Invoke(() => GbaPickerStatusText.Text = status); };
        _gbaLiveSession.Start();

        IReadOnlyDictionary<int, int> keyMap = profile.KeyMap;
        _gbaHook = new GlobalKeyboardHook(keyMap.Keys);
        _gbaHook.KeyChanged += (vkCode, isDown) =>
        {
            if (keyMap.TryGetValue(vkCode, out int button))
            {
                _gbaLiveSession?.SetButtonState(button, isDown);
            }
        };
        _gbaHook.EscapePressed += () => StopGbaSession("Você saiu do jogo.");
        _gbaHook.Install();

        PlayPongButton.IsEnabled = false;
        PlayRpgButton.IsEnabled = false;
        PlayGbaButton.IsEnabled = false;
        GbaSaveStateButton.IsEnabled = true;
        GbaLoadStateButton.IsEnabled = true;
        GbaPickerStatusText.Text = "Iniciando...";
    }

    /// <summary>One save-state slot per ROM, named after the ROM itself — see GbaSession.RequestSaveState/RequestLoadState.</summary>
    private static string GbaStatePath(string romPath)
    {
        string appData = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        string savesDir = Path.Combine(appData, "Brobot", "gba", "saves");
        return Path.Combine(savesDir, Path.GetFileNameWithoutExtension(romPath) + ".state");
    }

    private void GbaSaveStateButton_Click(object sender, RoutedEventArgs e)
    {
        if (_gbaLiveSession is not { IsRunning: true } session)
        {
            return;
        }
        session.RequestSaveState(GbaStatePath(session.RomPath));
    }

    private void GbaLoadStateButton_Click(object sender, RoutedEventArgs e)
    {
        if (_gbaLiveSession is not { IsRunning: true } session)
        {
            return;
        }
        session.RequestLoadState(GbaStatePath(session.RomPath));
    }

    /// <summary>
    /// The only things this app ever reads out of BrobotConnection's
    /// incoming frames — everything else in them is draw commands meant for
    /// Brobot Virtual Display, not this app. Already on the UI thread:
    /// FrameReceived is raised via a synchronous Dispatcher.Invoke inside
    /// BrobotConnection itself, so no marshaling is needed here.
    /// </summary>
    private void OnRawLine(string line)
    {
        if (line.StartsWith("DIAG ", StringComparison.Ordinal))
        {
            LogAiEvent($"[core] {line}");
            _lastDiagAt = DateTime.Now;
            System.Text.RegularExpressions.Match up = System.Text.RegularExpressions.Regex.Match(line, @"\bup=(\d+)");
            if (up.Success && long.TryParse(up.Groups[1].Value, out long upMs))
            {
                if (_lastCoreUptimeMs >= 0 && upMs < _lastCoreUptimeMs)
                {
                    LogConnection($"Peemo reiniciou sem a USB cair (uptime {_lastCoreUptimeMs}ms -> {upMs}ms) — reenviando tema/cor");
                    _wasConnected = false;
                }
                _lastCoreUptimeMs = upMs;
            }
        }
        if (line.StartsWith("FRAMEOK ", StringComparison.Ordinal)
            && ushort.TryParse(line["FRAMEOK ".Length..].Trim(), out ushort ackSeq))
        {
            _gbaLiveSession?.OnFrameAck(ackSeq);
        }
    }

    private void OnFrameReceived(IReadOnlyList<string> lines)
    {
        foreach (string line in lines)
        {
            if (line.StartsWith("FRAMEOK ", StringComparison.Ordinal))
            {
                string seqText = line["FRAMEOK ".Length..].Trim();
                if (_gbaAwaitingAck && ushort.TryParse(seqText, out ushort ackSeq) && ackSeq == _gbaSeq)
                {
                    double rttMs = (DateTime.UtcNow - _gbaFrameSentAt).TotalMilliseconds;
                    _gbaAwaitingAck = false;
                    if (ackSeq <= 5 || ackSeq % 50 == 0)
                    {
                        LogAiEvent($"[stream-teste] ack {ackSeq} rtt={rttMs:F0}ms");
                    }
                    if (_gbaFrameWasFull)
                    {
                        _gbaFullFrameCount++;
                        _gbaFullFrameRttTotalMs += rttMs;
                    }
                    else
                    {
                        _gbaPartialFrameCount++;
                        _gbaPartialFrameRttTotalMs += rttMs;
                    }
                    UpdateGbaStreamStats();
                }
                continue;
            }

            if (_gbaStreamRunning && line.TrimEnd() != "PRESENT")
            {
                // Anything else Core says mid-stream (a log line, an error,
                // an unexpected reply) is exactly what this log is for.
                LogAiEvent($"[stream-teste] linha inesperada do Peemo: {line}");
            }

            if (line.StartsWith("PONG OVER ", StringComparison.Ordinal))
            {
                string score = line["PONG OVER ".Length..].Trim();
                StopPongGame($"Última pontuação: {score}");
                return;
            }

            if (line.StartsWith("RPG OVER ", StringComparison.Ordinal))
            {
                string result = line["RPG OVER ".Length..].Trim();
                string message = result switch
                {
                    "VICTORY" => "Vitória!",
                    "DEFEAT" => "Você perdeu...",
                    "FLED" => "Fugiu da batalha.",
                    _ => result,
                };
                if (result == "VICTORY")
                {
                    _achievements.OnRpgVictory();
                }
                StopRpgBattle(message);
                return;
            }
        }
    }

    /// <summary>
    /// Installing/uninstalling edits the user's global Claude Code
    /// settings.json (see ClaudeCodeHookInstaller) — a persistent, explicit
    /// action the user opts into via this button, rather than something tied
    /// to a checkbox's on/off state.
    /// </summary>
    private void PensamentosIaInstallButton_Click(object sender, RoutedEventArgs e)
    {
        // Same button for every provider that has an installer; which one it
        // acts on is whatever the ComboBox says (see SelectedAiProvider).
        AiProvider? provider = SelectedAiProvider();
        if (provider == null)
        {
            return;
        }

        try
        {
            if (provider.IsInstalled())
            {
                provider.Uninstall();
                StopAiThoughtsListenerIfUnused();
            }
            else
            {
                provider.Install();
                StartAiThoughtsListener();
            }
        }
        catch (Exception ex)
        {
            PensamentosIaStatusText.Text = $"Falha: {ex.Message}";
            return;
        }

        RefreshAiThoughtsInstallUi();
    }

    /// <summary>
    /// Drives two unrelated systems from one picker: ThemeManager.Apply
    /// changes this app's own WPF skin, and the SendCommand below changes
    /// how Core itself draws the display (see PROTOCOL.md's THEME command)
    /// — they just happen to both be about "appearance". This used to be a
    /// separate "Tela do Peemo" checkbox card; folded in here instead, since
    /// from the user's point of view Peemo Classic/Peemo Matrix is a single
    /// choice, not two.
    /// </summary>
    private void TemaComboBox_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!IsInitialized || TemaComboBox.SelectedItem is not ThemeManager.ThemeInfo theme)
        {
            return;
        }

        ThemeManager.Apply(theme.Key);
        _connection.SendCommand($"THEME {theme.CoreTheme}");
        RefreshClassicColorVisibility(theme);
        _achievements.OnThemeSelected(theme.CoreTheme);
        UpdateLightHotkey(theme.CoreTheme);

        SenderSettings settings = SenderSettings.Load();
        settings.Theme = theme.Key;
        settings.Save();
    }

    /// <summary>
    /// Core clears its lights-off flag on every THEME command, so selecting
    /// any theme resets ours too; the hotkey itself only exists on Tamagotchi.
    /// </summary>
    private void UpdateLightHotkey(string coreTheme)
    {
        _lightHotkey?.Dispose();
        _lightHotkey = null;
        _tamaLightOff = false;

        if (coreTheme != "TAMAGOTCHI")
        {
            return;
        }

        var hotkey = new GlobalHotkey(this, HotkeyModifiers.Control | HotkeyModifiers.Shift, VK_L);
        if (hotkey.IsRegistered)
        {
            hotkey.Pressed += ToggleTamaLight;
            _lightHotkey = hotkey;
        }
        else
        {
            hotkey.Dispose();
            LogAiEvent("GlobalHotkey CTRL+SHIFT+L registration failed (combo already in use?).");
        }
    }

    private void ToggleTamaLight()
    {
        _tamaLightOff = !_tamaLightOff;
        _connection.SendCommand(_tamaLightOff ? "LIGHT OFF" : "LIGHT ON");
        LogConnection(_tamaLightOff ? "luz do Peemo apagada (CTRL+SHIFT+L)" : "luz do Peemo acesa (CTRL+SHIFT+L)");
    }

    /// <summary>
    /// The color picker only ever does anything on Peemo Classic — Core
    /// ignores CLASSICCOLOR on every other theme (see PROTOCOL.md/Face.cpp)
    /// — so it's hidden rather than left enabled-but-inert for the rest.
    /// </summary>
    private void RefreshClassicColorVisibility(ThemeManager.ThemeInfo theme)
    {
        ClassicColorComboBox.Visibility = theme.Key == ThemeManager.DefaultTheme
            ? Visibility.Visible
            : Visibility.Collapsed;
    }

    /// <summary>
    /// CLASSICCOLOR is a persistent device flag exactly like THEME/SOUND/
    /// SCANLINES (see PROTOCOL.md) — Core just remembers whatever was last
    /// sent. This picker is only visible while Peemo Classic is selected
    /// (see RefreshClassicColorVisibility), so this only ever fires then.
    /// </summary>
    private void ClassicColorComboBox_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!IsInitialized || ClassicColorComboBox.SelectedItem is not ThemeManager.ClassicColorInfo color)
        {
            return;
        }

        _connection.SendCommand($"CLASSICCOLOR {color.CoreColor}");

        SenderSettings settings = SenderSettings.Load();
        settings.ClassicColor = color.Key;
        settings.Save();
    }

    /// <summary>
    /// SOUND is a persistent device flag, same shape as THEME — Core just
    /// remembers whatever was last sent, with no expiry/typewriter/priority
    /// logic to worry about, so there's nothing to explicitly clear on
    /// uncheck (unlike FACE MUSIC/WATCHING/PLAYING/THINKING elsewhere here).
    /// </summary>
    private void SonsCheckBox_CheckedChanged(object sender, RoutedEventArgs e)
    {
        _connection.SendCommand(SonsCheckBox.IsChecked == true ? "SOUND ON" : "SOUND OFF");
    }

    /// <summary>Same shape as SonsCheckBox_CheckedChanged — SCANLINES is the other persistent device flag (see PROTOCOL.md).</summary>
    private void ScanlinesCheckBox_CheckedChanged(object sender, RoutedEventArgs e)
    {
        _connection.SendCommand(ScanlinesCheckBox.IsChecked == true ? "SCANLINES ON" : "SCANLINES OFF");
    }

    /// <summary>
    /// Starts/stops the Gradle- and MSBuild/dotnet-build-via-process-watching
    /// monitors, plus the global git hook (GitHookInstaller) and the
    /// AiThoughtsListener it reports through -- same one-checkbox-many-
    /// watchers shape Notificações already uses for
    /// NotificationMonitor/TeamsNotificationWatcher/LiveCallMonitor. Each is
    /// independently best-effort: one failing to start never blocks the
    /// others or the checkbox itself.
    ///
    /// The git hook and the AI-hooks bridge (Atividade da IA) both report
    /// over the same AiThoughtsListener/port 5591, so this only stops the
    /// listener when *neither* feature still needs it -- unchecking this box
    /// must not cut off Atividade da IA if that's separately installed, and
    /// uninstalling Atividade da IA (PensamentosIaInstallButton_Click) must
    /// not cut off this box's git events either.
    ///
    /// Visual Studio's own build reporting comes from a completely separate
    /// path now: Brobot.VSExtension, a real VSIX package loaded in-process by
    /// devenv.exe, reporting over AiThoughtsListener the same way a Claude
    /// Code hook does (see MainWindow.OnAiThoughtReceived's VsBuildStarted/
    /// VsBuildSucceeded/VsBuildFailed cases) -- not started/stopped from here
    /// at all, since it isn't a monitor this process owns. There is
    /// deliberately no COM-automation (DTE) monitor for Visual Studio in
    /// *this* process, and none should be added back here: two separate
    /// attempts -- one with no message filter, one with a proper
    /// IOleMessageFilter registered (the standard, documented fix for
    /// exactly this class of problem) -- both hung Visual Studio itself the
    /// moment a build started, reported directly both times. That's exactly
    /// why the VSIX exists: same DTE BuildEvents, called in-process from
    /// inside devenv.exe instead of cross-process into it.
    ///
    /// VisualStudioOutputMonitor (reading the Output window's own text via
    /// UI Automation) was this app's build-detection answer before the VSIX
    /// existed, and is no longer wired up here -- confirmed live that the
    /// VSIX reports both Started and Succeeded/Failed reliably, with none of
    /// the "Output tab has to actually be selected" caveat, and running both
    /// at once was producing two separate, differently-worded notifications
    /// for the same build. The class itself is left in place rather than
    /// deleted, in case the VSIX ever needs a fallback.
    /// </summary>
    private void BuildCheckBox_CheckedChanged(object sender, RoutedEventArgs e)
    {
        if (BuildCheckBox.IsChecked == true)
        {
            try
            {
                _gradleBuildMonitor = new GradleBuildLogMonitor();
                _gradleBuildMonitor.BuildStateChanged += OnGradleLogBuildStateChanged;
                _gradleBuildMonitor.TailError += ex => LogAiEvent($"GradleBuildLogMonitor.TailFile threw: {ex}");
                _gradleBuildMonitor.Start();
            }
            catch (Exception ex)
            {
                LogAiEvent($"GradleBuildLogMonitor.Start threw: {ex}");
                _gradleBuildMonitor?.Dispose();
                _gradleBuildMonitor = null;
            }

            try
            {
                _msBuildProcessMonitor = new MsBuildProcessMonitor();
                _msBuildProcessMonitor.BuildStateChanged += (state, project) => OnBuildStateChanged("MSBuild", state, project);
                _msBuildProcessMonitor.Error += ex => LogAiEvent($"MsBuildProcessMonitor threw: {ex}");
                _msBuildProcessMonitor.Start();
            }
            catch (Exception ex)
            {
                LogAiEvent($"MsBuildProcessMonitor.Start threw: {ex}");
                _msBuildProcessMonitor?.Dispose();
                _msBuildProcessMonitor = null;
            }

            try
            {
                GitHookInstaller.Install();
                StartAiThoughtsListener();
            }
            catch (Exception ex)
            {
                LogAiEvent($"GitHookInstaller.Install threw: {ex}");
            }
        }
        else
        {
            _gradleBuildMonitor?.Dispose();
            _gradleBuildMonitor = null;
            _msBuildProcessMonitor?.Dispose();
            _msBuildProcessMonitor = null;

            try
            {
                GitHookInstaller.Uninstall();
            }
            catch (Exception ex)
            {
                LogAiEvent($"GitHookInstaller.Uninstall threw: {ex}");
            }
            StopAiThoughtsListenerIfUnused();
        }
    }

    // Last IdeBuild* event from the IntelliJ plugin. The plugin reports a
    // build's start and end directly; the Gradle daemon log reports the same
    // two moments up to one poll (2s) later, so a log event arriving shortly
    // after a plugin event is the same build seen twice. A build from a
    // terminal has no plugin event next to it and still gets through.
    private DateTime _lastIdeBuildEventAt = DateTime.MinValue;
    private static readonly TimeSpan IdeBuildDedupWindow = TimeSpan.FromSeconds(15);

    private void OnGradleLogBuildStateChanged(BuildState state, string? project)
    {
        if (DateTime.UtcNow - _lastIdeBuildEventAt < IdeBuildDedupWindow)
        {
            return;
        }

        OnBuildStateChanged("Gradle", state, project);
    }

    /// <summary>
    /// The git hook and Atividade da IA share one AiThoughtsListener -- this
    /// is the "does anyone still need it" check both features' off-switches
    /// run through before actually tearing the listener down, so turning one
    /// off never silences the other.
    /// </summary>
    private void StopAiThoughtsListenerIfUnused()
    {
        if (ClaudeCodeHookInstaller.IsInstalled() || CodexHookInstaller.IsInstalled() || GitHookInstaller.IsInstalled())
        {
            return;
        }

        _aiThoughtsListener?.Dispose();
        _aiThoughtsListener = null;
        ClearAiThoughtFaceIfActive();
        ClearAiStatsIfActive();
    }

    /// <summary>
    /// Plain FACE/MSG, not NOTIFY -- a normal foreground message like the AI
    /// hook bridge's own PreToolUse/Stop/PostToolUseFailure already send
    /// (see ClaudeCodeHookInstaller's own notes), not a full-screen
    /// interruption. These are momentary, non-sticky expressions -- unlike
    /// MEETING/MUSIC/WATCHING/PLAYING, nothing here holds the screen, so
    /// there's no tier to fight over; Core auto-clears the message on its
    /// own MESSAGE_DURATION_MS after it finishes typing, so nothing needs to
    /// be explicitly cleared here afterward. projectName, when a source
    /// could extract one (see each monitor's/the VSIX's own extraction), is
    /// the whole subject of the message -- "Build NFePack.Service.Core
    /// iniciado!" -- since naming the actual project is more useful than
    /// naming which internal mechanism noticed it. sourceLabel only shows up
    /// as a parenthesized fallback subject on the rare source/build that
    /// couldn't tell which project it was ("Build (Gradle) iniciado!"),
    /// since Peemo's screen would otherwise say nothing about it at all.
    /// </summary>
    private void OnBuildStateChanged(string sourceLabel, BuildState state, string? projectName)
    {
        string subject = string.IsNullOrEmpty(projectName) ? $"({sourceLabel})" : projectName;
        Dispatcher.Invoke(() =>
        {
            switch (state)
            {
                case BuildState.Started:
                    _connection.SendCommand("FACE BUILDING");
                    _connection.SendCommand($"MSG Build {subject} iniciado!");
                    break;
                case BuildState.Successful:
                    _connection.SendCommand("FACE FINISHED");
                    _connection.SendCommand($"MSG Build {subject} concluído!");
                    _dailyReport.RecordBuildSuccess();
                    break;
                case BuildState.Failed:
                    _connection.SendCommand("FACE ERROR");
                    _connection.SendCommand($"MSG Build {subject} falhou!");
                    _dailyReport.RecordBuildFailure();
                    break;
            }
        });
    }

    private void SyncTemaComboBoxSelection(SenderSettings settings)
    {
        TemaComboBox.SelectedItem = ThemeManager.Available.FirstOrDefault(t => t.Key == settings.Theme)
            ?? ThemeManager.Available.First(t => t.Key == ThemeManager.DefaultTheme);
    }

    private void SyncClassicColorComboBoxSelection(SenderSettings settings)
    {
        ClassicColorComboBox.SelectedItem = ThemeManager.AvailableClassicColors.FirstOrDefault(c => c.Key == settings.ClassicColor)
            ?? ThemeManager.AvailableClassicColors.First(c => c.Key == ThemeManager.DefaultClassicColor);
    }

    private void PensamentosIaComboBox_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        // The ComboBox's SelectedIndex="0" in XAML fires this during
        // InitializeComponent itself, before sibling controls declared later
        // in the markup (like the Instalar/Desinstalar button) have been
        // assigned to their fields yet — IsInitialized only turns true once
        // InitializeComponent finishes, so this skips that premature firing.
        // RestoreSettings() makes its own direct call to refresh the UI once
        // everything is actually ready.
        if (!IsInitialized)
        {
            return;
        }

        RefreshAiThoughtsInstallUi();
    }

    private void StartAiThoughtsListener()
    {
        if (_aiThoughtsListener != null)
        {
            return; // already running
        }

        _aiThoughtsListener = new AiThoughtsListener();
        _aiThoughtsListener.ThoughtReceived += OnAiThoughtReceived;
        try
        {
            _aiThoughtsListener.Start(AiThoughtsPort);
        }
        catch (Exception ex)
        {
            PensamentosIaStatusText.Text = $"Falha ao iniciar: {ex.Message}";
            _aiThoughtsListener.Dispose();
            _aiThoughtsListener = null;
        }
    }

    /// <summary>One AI tool whose hooks this card can install: its installer's three calls.</summary>
    private sealed record AiProvider(string Name, Func<bool> IsInstalled, Action Install, Action Uninstall);

    private static readonly AiProvider[] AiProviders =
    {
        new("Claude", ClaudeCodeHookInstaller.IsInstalled, ClaudeCodeHookInstaller.Install, ClaudeCodeHookInstaller.Uninstall),
        new("Codex", CodexHookInstaller.IsInstalled, CodexHookInstaller.Install, CodexHookInstaller.Uninstall),
    };

    /// <summary>The ComboBox's provider, or null for one with no installer yet (Gemini/Cursor/Outro).</summary>
    private AiProvider? SelectedAiProvider()
    {
        string? name = (PensamentosIaComboBox.SelectedItem as ComboBoxItem)?.Content as string;
        return AiProviders.FirstOrDefault(p => p.Name == name);
    }

    /// <summary>
    /// Reflects the *actual* on-disk install state (read fresh, not cached)
    /// of whichever provider is selected, so this stays correct even if a
    /// config file was hand-edited or the tool reinstalled since Peemo last
    /// checked. Claude and Codex each install independently — both can be on
    /// at once, and their messages are told apart on screen by the
    /// "Claude: " / "Codex: " prefix. The button is disabled for the
    /// providers that don't have an installer yet.
    /// </summary>
    private void RefreshAiThoughtsInstallUi()
    {
        AiProvider? provider = SelectedAiProvider();
        bool installed = provider?.IsInstalled() ?? false;

        PensamentosIaInstallButton.Content = installed ? "Desinstalar" : "Instalar";
        PensamentosIaInstallButton.IsEnabled = provider != null;

        if (provider == null)
        {
            PensamentosIaStatusText.Text = "Instalação automática disponível só para Claude Code e Codex por enquanto.";
        }
        else if (!installed)
        {
            PensamentosIaStatusText.Text = string.Empty;
        }
        else if (provider.Name == "Codex")
        {
            // Codex only runs a hook the user has reviewed, and nothing here
            // can (or should) approve it for them — see CodexHookInstaller.
            PensamentosIaStatusText.Text = CodexHookInstaller.HooksDisabledInConfig()
                ? "Instalado, mas os hooks estão desligados no config.toml do Codex ([features] hooks = false)."
                : $"Instalado na porta {AiThoughtsPort}. Aprove os hooks no Codex: Configurações > Hooks (ou /hooks no CLI).";
        }
        else
        {
            PensamentosIaStatusText.Text = $"Instalado — escutando eventos na porta {AiThoughtsPort}";
        }
    }

    /// <summary>
    /// Appends one line to %AppData%\Broboti-events.log.
    ///
    /// The AI bridge is a race between short-lived processes that Peemo shows
    /// the *result* of, one message at a time, so "the greeting vanished"
    /// looks identical from the outside whatever caused it — a clear, a
    /// message applied out of order, or a second event nobody expected. This
    /// log is the only place the actual sequence and timing is visible.
    /// Capped and self-truncating rather than rotated: it exists to be read
    /// right after reproducing something, not to be kept.
    /// Never allowed to throw — a failure to write a diagnostic must not take
    /// down the event that was being diagnosed.
    /// </summary>
    private static void LogConnection(string line)
    {
        try
        {
            string? dir = Path.GetDirectoryName(ConnectionLogPath);
            if (dir != null)
            {
                Directory.CreateDirectory(dir);
            }

            var info = new FileInfo(ConnectionLogPath);
            if (info.Exists && info.Length > ConnectionLogMaxBytes)
            {
                File.Move(ConnectionLogPath, ConnectionLogPath + ".old", overwrite: true);
            }

            File.AppendAllText(
                ConnectionLogPath,
                $"{DateTime.Now:yyyy-MM-dd HH:mm:ss.fff}  {line}{Environment.NewLine}");
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
        }
    }

    private static void LogAiEvent(string line)
    {
        try
        {
            string? dir = Path.GetDirectoryName(AiEventLogPath);
            if (dir != null)
            {
                Directory.CreateDirectory(dir);
            }

            var info = new FileInfo(AiEventLogPath);
            if (info.Exists && info.Length > AiEventLogMaxBytes)
            {
                File.Delete(AiEventLogPath);
            }

            File.AppendAllText(
                AiEventLogPath,
                $"{DateTime.Now:HH:mm:ss.fff}  {line}{Environment.NewLine}");
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
        }
    }

    /// <summary>
    /// Sends one MSG, falling back to <paramref name="fallback"/> when the hook
    /// had nothing to say. A hook's text is optional by design — the payload
    /// may not carry the field, or may carry it empty — and "MSG" with no
    /// argument means *clear the message* on Core (see PROTOCOL.md), so
    /// forwarding a null through would silently wipe the screen instead of
    /// saying something. A null fallback therefore means "say nothing at all"
    /// rather than "clear what's there".
    ///
    /// Every AI message goes through here rather than calling SendCommand
    /// directly, so <see cref="_aiMessageHoldUntil"/> only has to be honoured
    /// in one place.
    ///
    /// <paramref name="speaker"/> is which AI said it ("Claude", "Codex"),
    /// prefixed as "Claude: ..." and fitted to the screen by
    /// <see cref="AiMessageFit"/> so the prefix never scrolls away. Null for
    /// the non-AI sources that share this choke point (the git hook), which
    /// keep their plain messages. Returns what was actually sent, or null
    /// when nothing was.
    /// </summary>
    private string? SendAiMessage(string? text, string? fallback = null, bool force = false, string? speaker = null)
    {
        string? message = string.IsNullOrWhiteSpace(text) ? fallback : text.Trim();
        if (string.IsNullOrWhiteSpace(message))
        {
            return null;
        }

        if (speaker != null)
        {
            message = AiMessageFit.Fit(speaker, message);
        }

        if (!force && DateTime.UtcNow < _aiMessageHoldUntil)
        {
            // The session greeting is still typing itself in — see HoldAiMessagesWhileTyping.
            LogAiEvent($"   (segurado, saudacao ainda digitando) MSG {message}");
            return null;
        }

        _connection.SendCommand($"MSG {message}");
        return message;
    }

    /// <summary>
    /// Who an AI event came from, for the "Claude: " / "Codex: " prefix. The
    /// hook scripts say so themselves ("Codex:PreToolUse ..."); a bare event
    /// name can only be the Claude Code bridge, which is the one that existed
    /// before the prefix did — e.g. a status line or hook process that was
    /// already running across an upgrade.
    /// </summary>
    private static string AiSpeaker(AiThoughtEvent thought) =>
        string.IsNullOrWhiteSpace(thought.Source) ? ClaudeSpeaker : thought.Source.Trim();

    private const string ClaudeSpeaker = "Claude";
    private const string CodexSpeaker = "Codex";

    /// <summary>
    /// Keeps the next second or so of AI messages from overwriting one that
    /// still has characters left to type.
    ///
    /// This exists for exactly one event. A session starting is the single
    /// moment when three things fire within a few hundred milliseconds of each
    /// other — SessionStart's greeting, UserPromptSubmit's "Pensando...", and
    /// the status line, which Claude Code runs once on session start whether or
    /// not a prompt was submitted — so the greeting was reliably being replaced
    /// mid-word, a second or so before it had finished saying which project it
    /// had opened. Everywhere else, a message replacing an older one promptly
    /// is the wanted behaviour, not a bug: a tool description that lagged
    /// behind the tool actually running would be worse than one that cut the
    /// previous description short.
    ///
    /// The window is measured from the message's own length rather than fixed
    /// at a second, because a second isn't enough: at Core's typing rate the
    /// usual greeting takes about 1.2s, and a long folder name pushes that
    /// further.
    /// </summary>
    private void HoldAiMessagesWhileTyping(string message)
    {
        _aiMessageHoldUntil = DateTime.UtcNow.AddMilliseconds(
            message.Length * CoreTypingCharIntervalMs + AiMessageHoldMarginMs);
    }

    private void OnAiThoughtReceived(AiThoughtEvent thought)
    {
        // AiThoughtsListener raises this from its own worker thread, not the
        // UI thread — and strictly in arrival order, which is what makes the
        // log below a faithful record of the sequence rather than of whichever
        // thread happened to win.
        Dispatcher.Invoke(() =>
        {
            LogAiEvent($"<- {(thought.Source is { } src ? src + ":" : "")}{thought.Name} {thought.Text}".TrimEnd());
            _achievements.OnAiActivity();

            // Only the AI-agent cases below pass this on; the VSIX/IntelliJ/
            // git cases have no speaker and keep their messages unprefixed.
            string speaker = AiSpeaker(thought);

            switch (thought.Name)
            {
                case "SessionStart" when speaker != ClaudeSpeaker:
                    // Codex (or any future non-Claude bridge): same HAPPY +
                    // greeting as Claude's below, minus the account-switch
                    // check, which reads Claude Code's own ~/.claude.json and
                    // means nothing for another tool.
                    _connection.SendCommand("FACE HAPPY");
                    string otherGreeting = string.IsNullOrWhiteSpace(thought.Text) ? "Bora trabalhar!" : thought.Text.Trim();
                    string? sentOtherGreeting = SendAiMessage(otherGreeting, speaker: speaker);
                    LogAiEvent($"   -> MSG {sentOtherGreeting}");
                    HoldAiMessagesWhileTyping(sentOtherGreeting ?? otherGreeting);
                    _aiThoughtFaceActive = false;
                    break;

                case "SessionStart":
                    // HAPPY, not NEUTRAL: this is the one AI event that's
                    // unambiguously good news. It isn't sticky (it times out
                    // via FACE_OVERRIDE_DURATION_MS like every other
                    // foreground expression bar THINKING), so there's nothing
                    // to track for a later clear.
                    _connection.SendCommand("FACE HAPPY");

                    // Claude Code has no hook event for switching accounts —
                    // measured against the real desktop app, an account switch
                    // fires no Notification at all, only the usual SessionEnd/
                    // SessionStart burst any session restart produces. So this
                    // reads the actual signed-in account out of
                    // ~/.claude.json (see ClaudeCodeAccount) and compares it
                    // against the one recorded from the previous SessionStart,
                    // rather than trying to detect the switch from anything
                    // the hook delivers.
                    ClaudeAccount? account = ClaudeCodeAccount.TryRead();
                    SenderSettings sessionStartSettings = SenderSettings.Load(); // one read, used for both the compare and the update below
                    string greeting;

                    bool switched = account != null
                        && sessionStartSettings.LastClaudeAccountUuid is { Length: > 0 } previousUuid
                        && previousUuid != account.Uuid;

                    // Logged unconditionally (not just when something looks
                    // wrong) because the previous version of this feature
                    // silently never fired and there was no way to tell why
                    // from the log alone — only the hook's raw text was
                    // recorded, never this decision.
                    LogAiEvent(account == null
                        ? "   (conta: ~/.claude.json sem oauthAccount legivel)"
                        : $"   (conta: {account.Uuid} \"{account.DisplayName}\", salva: " +
                          $"\"{(string.IsNullOrEmpty(sessionStartSettings.LastClaudeAccountUuid) ? "(nenhuma)" : sessionStartSettings.LastClaudeAccountUuid)}\", trocou: {switched})");

                    if (switched)
                    {
                        // The account-switch greeting wins outright over the
                        // generic one below — knowing *who* just signed in is
                        // more specific than "bora trabalhar em <pasta>", and
                        // switching accounts lands you in the home directory
                        // anyway, where there's no project name to offer instead.
                        // "Conta trocada", not "Conta do Claude trocada": the
                        // "Claude: " prefix SendAiMessage adds already says whose.
                        greeting = $"Conta trocada para {account!.DisplayName}!";
                    }
                    else
                    {
                        greeting = string.IsNullOrWhiteSpace(thought.Text)
                            ? "Bora trabalhar!"
                            : thought.Text.Trim();
                    }

                    if (account != null && sessionStartSettings.LastClaudeAccountUuid != account.Uuid)
                    {
                        // Recorded immediately, like a discovered network
                        // address — this is a fact about which account is
                        // signed in, not a preference to wait on "Salvar
                        // configurações" for.
                        sessionStartSettings.LastClaudeAccountUuid = account.Uuid;
                        sessionStartSettings.Save();
                    }

                    // The hold window is measured from what actually went out,
                    // prefix included — "Claude: " is 8 more characters to type.
                    string? sentGreeting = SendAiMessage(greeting, speaker: speaker);
                    LogAiEvent($"   -> MSG {sentGreeting}");
                    HoldAiMessagesWhileTyping(sentGreeting ?? greeting);
                    _aiThoughtFaceActive = false;
                    break;

                case "UserPromptSubmit":
                    // THINKING is sticky on Core (holds until PreToolUse/Stop/etc.
                    // picks something else), so it needs the same explicit-clear
                    // handling as MUSIC/WATCHING below.
                    _connection.SendCommand("FACE THINKING");
                    SendAiMessage(null, "Pensando...", speaker: speaker);
                    _aiThoughtFaceActive = true;
                    break;

                case "PreToolUse":
                    _connection.SendCommand("FACE READING");
                    SendAiMessage(thought.Text, speaker: speaker);
                    _aiThoughtFaceActive = false; // READING isn't sticky — it auto-reverts on its own
                    break;

                case "PostToolUseFailure":
                    // The only event in the whole bridge that legitimately
                    // means ERROR. Core's Expression::FAILED (spelled ERROR on
                    // the wire) and Buzzer's three-trill "uh-oh" cue both
                    // existed with nothing ever triggering them from the AI
                    // side until this event was installed.
                    _connection.SendCommand("FACE ERROR");
                    SendAiMessage(thought.Text, "Deu erro na ferramenta.", speaker: speaker);
                    _aiThoughtFaceActive = false;
                    break;

                case "PermissionRequest":
                    // The one AI event that is genuinely an interruption:
                    // Claude has stopped and cannot continue until you look at
                    // the terminal. That's what the notification tier is for —
                    // whole screen, 10s, expires on its own (see PROTOCOL.md's
                    // NOTIFY), rather than a MSG that would queue politely
                    // behind whatever is already up. READING carries it because
                    // its "olha aqui" chirp is already the sound for exactly
                    // this, and asking permission isn't an error.
                    // Prefixed and fitted like a MSG, but to NOTIFY's own
                    // wrap (26 wide, not 24): with two agents running, *which*
                    // one is waiting on you is the whole point of the alert.
                    string permissionText = AiMessageFit.Fit(
                        speaker,
                        string.IsNullOrWhiteSpace(thought.Text) ? "Preciso da sua permissao!" : thought.Text.Trim(),
                        AiMessageFit.NotificationCharsPerLine,
                        AiMessageFit.NotificationLines);
                    SendNotification($"NOTIFY READING {permissionText}");
                    break;

                case "PermissionDenied":
                    _connection.SendCommand("FACE ERROR");
                    SendAiMessage(thought.Text, "Bloqueado.", speaker: speaker);
                    _aiThoughtFaceActive = false;
                    break;

                case "SubagentStart":
                    // A subagent working is still the AI thinking, so this
                    // shares THINKING (and its sticky handling) with
                    // UserPromptSubmit rather than inventing an expression:
                    // what changed is the message, not the state.
                    _connection.SendCommand("FACE THINKING");
                    SendAiMessage(thought.Text, "Chamei um subagente...", speaker: speaker);
                    _aiThoughtFaceActive = true;
                    break;

                case "SubagentStop":
                    // No FACE: the main agent is still working, and saying
                    // FINISHED here would announce an ending that hasn't
                    // happened. Same no-FACE reasoning as Notification below.
                    SendAiMessage(thought.Text, "O subagente finalizou!", speaker: speaker);
                    break;

                case "PreCompact":
                    _connection.SendCommand("FACE THINKING");
                    SendAiMessage(null, "Organizando a memoria...", speaker: speaker);
                    _aiThoughtFaceActive = true;
                    break;

                case "PostCompact":
                    _connection.SendCommand("FACE FINISHED");
                    SendAiMessage(null, "Memoria organizada!", speaker: speaker);
                    _aiThoughtFaceActive = false;
                    break;

                case "StopFailure":
                    // The turn ended on an API error rather than on an answer,
                    // so it gets ERROR where Stop gets FINISHED.
                    _connection.SendCommand("FACE ERROR");
                    SendAiMessage(null, "Deu ruim na API...", speaker: speaker);
                    _aiThoughtFaceActive = false;
                    break;

                case "Interrupt":
                    // Codex only (Claude Code has no such hook). The user
                    // stopped the turn, so no Stop follows — without this the
                    // sticky THINKING from UserPromptSubmit would stay up until
                    // the next prompt. NEUTRAL rather than FINISHED or ERROR:
                    // nothing finished and nothing broke, it was just stopped.
                    _connection.SendCommand("FACE NEUTRAL");
                    SendAiMessage(null, "Ok, parei por aqui.", speaker: speaker);
                    _aiThoughtFaceActive = false;
                    break;

                case "PreModelSwitch":
                case "PostModelSwitch":
                case "TaskCreated":
                case "TaskCompleted":
                case "CwdChanged":
                    // Housekeeping events: worth saying, not worth a face.
                    // TaskCreated/TaskCompleted carry no text of their own, so
                    // the phrase lives here rather than in the hook script,
                    // which has nothing to read for them.
                    // A null fallback means "say nothing at all": the model
                    // switches and CwdChanged carry no text of their own worth
                    // announcing when the hook couldn't name what changed
                    // (CwdChanged into the home directory, say), and a bare
                    // "..." on screen is worse than silence.
                    SendAiMessage(thought.Text, thought.Name switch
                    {
                        "TaskCreated" => "Anotei uma tarefa nova.",
                        "TaskCompleted" => "Tarefa concluida!",
                        _ => null,
                    }, speaker: speaker);
                    break;

                case "Notification":
                    // No FACE change: a notification (e.g. "waiting for permission")
                    // isn't itself an expression, just something worth saying.
                    SendAiMessage(thought.Text, speaker: speaker);
                    break;

                case "ContextUsage":
                    // Sent by peemo-claude-statusline.ps1 (Claude Code's statusLine
                    // command, not a hook — see ClaudeCodeHookInstaller) on every
                    // new assistant message. No FACE change, same reasoning as
                    // Notification — this is a stat, not an expression.
                    // Claude Code runs the status line once on session start,
                    // so this is one of the two things that used to land on top
                    // of the greeting before it had finished typing.
                    SendAiMessage(thought.Text, speaker: speaker);
                    break;

                case "AiStats":
                    // Straight passthrough: the status line script already
                    // formatted the fields exactly as PROTOCOL.md's AISTATS
                    // wants them, and nothing here has an opinion about how
                    // Core draws them — that's Core's call, same as every
                    // other command this app sends.
                    _connection.SendCommand($"AISTATS {thought.Text}");
                    _aiStatsActive = true;
                    break;

                case "Stop":
                    // Deliberately always the fixed phrase, not
                    // thought.Text (the first sentence of last_assistant_message,
                    // still sent by the hook script): the actual answer text
                    // ended up on Peemo's screen unfiltered, which reads fine
                    // for a short reply but odd/exposing for a longer or more
                    // technical one — a plain "done" beat surfacing Claude's
                    // own words verbatim.
                    _connection.SendCommand("FACE FINISHED");
                    SendAiMessage("Terminei!", speaker: speaker);
                    _aiThoughtFaceActive = false;
                    break;

                case "SessionEnd":
                    // A SessionEnd landing inside the greeting's window is,
                    // by construction, the *previous* session's — starting a
                    // new conversation (or /clear) ends the old session and
                    // begins a new one, and those are two separate hook
                    // processes with no ordering between them. Honouring it
                    // would wipe a greeting that went up a moment ago and is
                    // still typing itself in, which is exactly the "manda e
                    // depois manda um comando pra limpar" symptom. A session
                    // that genuinely ends a second after starting loses only
                    // a tidy-up it will get again on the next SessionEnd.
                    if (DateTime.UtcNow < _aiMessageHoldUntil)
                    {
                        LogAiEvent("   (SessionEnd ignorado: e da sessao anterior)");
                        break;
                    }

                    _connection.SendCommand("FACE NEUTRAL");
                    _connection.SendCommand("MSG");
                    // AISTATS only ever comes from Claude Code's status line,
                    // so a Codex session ending must not wipe a Claude
                    // session's numbers that are still live.
                    if (speaker == ClaudeSpeaker)
                    {
                        ClearAiStatsIfActive();
                    }
                    _aiThoughtFaceActive = false;
                    break;

                // From Brobot.VSExtension (BrobotBuildWatcherPackage), not a
                // Claude Code hook — same AiThoughtsListener wire, since it's
                // the exact same "one line, EVENTNAME optional text" shape.
                // Routed through the same OnBuildStateChanged Gradle/MSBuild
                // already use rather than duplicating its FACE/MSG logic
                // here. thought.Text is the specific project being compiled
                // (from EnvDTE's own OnBuildProjConfigBegin/Done, not the
                // solution as a whole), which is why "Visual Studio" only
                // ever shows up here as OnBuildStateChanged's fallback
                // subject, not as a label prefixing every message the way it
                // used to when VisualStudioOutputMonitor was still active.
                case "VsBuildStarted":
                    OnBuildStateChanged("Visual Studio", BuildState.Started, string.IsNullOrWhiteSpace(thought.Text) ? null : thought.Text.Trim());
                    break;

                case "VsBuildSucceeded":
                    OnBuildStateChanged("Visual Studio", BuildState.Successful, string.IsNullOrWhiteSpace(thought.Text) ? null : thought.Text.Trim());
                    break;

                case "VsBuildFailed":
                    OnBuildStateChanged("Visual Studio", BuildState.Failed, string.IsNullOrWhiteSpace(thought.Text) ? null : thought.Text.Trim());
                    break;

                // From Brobot.IntelliJPlugin (PeemoBuildListener) -- the
                // IntelliJ counterpart of the VSIX above, same wire. thought.Text
                // is the Gradle project's name. Stamping _lastIdeBuildEventAt
                // is what keeps GradleBuildLogMonitor quiet about this same
                // build (see OnGradleLogBuildStateChanged).
                case "IdeBuildStarted":
                    _lastIdeBuildEventAt = DateTime.UtcNow;
                    OnBuildStateChanged("IntelliJ", BuildState.Started, string.IsNullOrWhiteSpace(thought.Text) ? null : thought.Text.Trim());
                    break;

                case "IdeBuildSucceeded":
                    _lastIdeBuildEventAt = DateTime.UtcNow;
                    OnBuildStateChanged("IntelliJ", BuildState.Successful, string.IsNullOrWhiteSpace(thought.Text) ? null : thought.Text.Trim());
                    break;

                case "IdeBuildFailed":
                    _lastIdeBuildEventAt = DateTime.UtcNow;
                    OnBuildStateChanged("IntelliJ", BuildState.Failed, string.IsNullOrWhiteSpace(thought.Text) ? null : thought.Text.Trim());
                    break;

                // From peemo-git-hook.ps1 via a global git hook (see
                // GitHookInstaller) -- same AiThoughtsListener wire as the
                // Claude Code bridge and the VSIX, installed/uninstalled
                // alongside the Gradle/MSBuild monitors by
                // BuildCheckBox_CheckedChanged ("Ferramentas de Dev").
                // post-commit/post-merge only ever fire once the operation
                // already succeeded -- git itself stops before invoking them
                // on a failed/conflicted one -- so there's no Failed case to
                // mirror OnBuildStateChanged's three-state shape with.
                case "GitCommit":
                    _connection.SendCommand("FACE FINISHED");
                    SendAiMessage(thought.Text, fallback: "Commit feito!");
                    _dailyReport.RecordCommit();
                    break;

                case "GitMerge":
                    _connection.SendCommand("FACE FINISHED");
                    SendAiMessage(thought.Text, fallback: "Merge concluído!");
                    break;

                case "GitCheckout":
                    // No FACE: switching branches isn't an outcome the way a
                    // commit/merge/push is, same "housekeeping" reasoning as
                    // CwdChanged above.
                    SendAiMessage(thought.Text, fallback: "Trocou de branch.");
                    break;

                case "GitPush":
                    // There's no client-side git hook for "push succeeded" --
                    // pre-push is the only push hook available, and it fires
                    // before the network round-trip. BUILDING reads as "an
                    // operation is in flight", which fits a push in progress
                    // better than inventing a new expression Core doesn't have.
                    _connection.SendCommand("FACE BUILDING");
                    SendAiMessage(thought.Text, fallback: "Enviando push...");
                    break;
            }

            PensamentosIaStatusText.Text = thought.Source is { } eventSource
                ? $"Último evento: {eventSource} {thought.Name}"
                : $"Último evento: {thought.Name}";
        });
    }

    /// <summary>
    /// THINKING is sticky on Core, same as MUSIC/WATCHING — if the checkbox
    /// is turned off while it's showing, it has to be explicitly cleared or
    /// Brobot would be stuck glitching forever.
    /// </summary>
    private void ClearAiThoughtFaceIfActive()
    {
        if (!_aiThoughtFaceActive)
        {
            return;
        }

        _connection.SendCommand("FACE NEUTRAL");
        _connection.SendCommand("MSG");
        _aiThoughtFaceActive = false;
    }

    /// <summary>
    /// AISTATS is persistent on Core — nothing times it out, exactly like
    /// WEATHER/TIME/STATS (see PROTOCOL.md) — so a session that ends, or a
    /// bridge that gets uninstalled, has to say so explicitly or the last
    /// reading sits frozen in the AI tab forever, claiming a session is
    /// running that isn't.
    /// </summary>
    private void ClearAiStatsIfActive()
    {
        if (!_aiStatsActive)
        {
            return;
        }

        _connection.SendCommand("AISTATS");
        _aiStatsActive = false;
    }

    // Checkboxes take effect immediately (the monitors above start/stop the
    // moment you click one), but are only remembered across restarts once
    // "Salvar configurações" is pressed.
    /// <summary>
    /// Reveals the hidden "Modo teste" card after TestModeUnlockClicks
    /// clicks on the wordmark. Deliberately silent until it fires: a
    /// progress hint would turn a hidden gesture into a visible one.
    /// </summary>
    /// <summary>
    /// TabSubtitleText sits above the tab headers now, shared by all three
    /// tabs, rather than each TabItem carrying its own copy of this text —
    /// so switching tabs is what has to keep it in sync, instead of it just
    /// being part of whichever tab's content is showing.
    /// SelectionChanged is a bubbling routed event, and TabControl inherits
    /// it from the same Selector base ComboBox does — a selection change on
    /// any ComboBox nested inside a tab's own content (TemaComboBox,
    /// PensamentosIaComboBox, ...) bubbles all the way up and would fire this
    /// handler too, so it's guarded to only act when the TabControl itself
    /// is what actually changed selection.
    /// </summary>
    private void MainTabControl_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!ReferenceEquals(e.OriginalSource, MainTabControl))
        {
            return;
        }

        TabSubtitleText.Text = MainTabControl.SelectedIndex switch
        {
            0 => "Escolha as informações que o Peemo pode receber",
            1 => "O que o Peemo acompanha durante o seu dia de trabalho",
            2 => "O Peemo mostra o jogo na tela dele — você joga pelas setinhas do teclado",
            4 => "Reuniões detectadas nas notificações do Outlook",
            _ => string.Empty,
        };
    }

    private void LogoImage_MouseLeftButtonUp(object sender, MouseButtonEventArgs e)
    {
        if (TesteCard.Visibility == Visibility.Visible)
        {
            return;
        }

        DateTime now = DateTime.Now;
        _logoClickCount = (now - _lastLogoClick) <= TestModeUnlockWindow ? _logoClickCount + 1 : 1;
        _lastLogoClick = now;

        if (_logoClickCount < TestModeUnlockClicks)
        {
            return;
        }

        _logoClickCount = 0;
        ShowTestMode();

        // Persisted immediately rather than waiting for "Salvar
        // configurações": the gesture is the act of enabling it, and having
        // to also remember to save would just mean doing it again next launch.
        SenderSettings settings = SenderSettings.Load();
        settings.TestModeUnlocked = true;
        settings.Save();
    }

    private void ShowTestMode()
    {
        TesteCard.Visibility = Visibility.Visible;
        UpdateConnectionStatus(); // sets the buttons' enabled state for the current link
    }

    /// <summary>
    /// Sends one or more raw PROTOCOL.md lines, separated by '|'. Sequences
    /// are the common case when testing — a weather alert is a WEATHER
    /// followed by a NOTIFY, and the order between them is part of the
    /// contract (see OnWeatherUpdated) — and typing them one at a time makes
    /// that awkward to reproduce. SendCommand writes and flushes per line, so
    /// they reach Core in the order given.
    ///
    /// '|' is therefore reserved and cannot appear inside a message; there is
    /// no escape for it. That is a fair trade in a dev-only box, where
    /// sending a literal pipe to Peemo has no use and sending a sequence has
    /// plenty.
    /// </summary>
    private void SendTestInput(string raw)
    {
        if (string.IsNullOrWhiteSpace(raw))
        {
            return;
        }

        if (!_connection.IsConnected)
        {
            ShowTestStatus("Sem conexão com o Peemo.");
            return;
        }

        var sent = new List<string>();
        foreach (string part in raw.Split('|'))
        {
            string command = part.Trim();
            if (command.Length == 0)
            {
                continue; // tolerate a trailing pipe, or "a || b"
            }

            // Only the command token is upper-cased: Core matches commands
            // with strncmp against uppercase literals (see Protocol::dispatch),
            // so "face happy" would otherwise do nothing at all — but the rest
            // of the line is message text and has to survive as typed, accents
            // and casing included.
            int space = command.IndexOf(' ');
            string normalized = space < 0
                ? command.ToUpperInvariant()
                : command[..space].ToUpperInvariant() + command[space..];

            _connection.SendCommand(normalized);
            sent.Add(normalized);
        }

        if (sent.Count == 0)
        {
            return;
        }

        // The history keeps what was typed, pipes and all, so recalling a
        // sequence brings back the whole sequence rather than its last line.
        string entry = string.Join(" | ", sent);
        if (_testCommandHistory.Count == 0 || _testCommandHistory[^1] != entry)
        {
            _testCommandHistory.Add(entry);
        }
        _testHistoryIndex = -1;

        ShowTestStatus(sent.Count == 1
            ? "Enviado: " + sent[0]
            : $"Enviados {sent.Count} comandos: {entry}");
    }

    private void ShowTestStatus(string text) => TesteStatusText.Text = text;

    private void TesteEnviarButton_Click(object sender, RoutedEventArgs e)
    {
        SendTestInput(TesteComandoTextBox.Text);
        TesteComandoTextBox.Clear();
    }

    private void TesteAtalho_Click(object sender, RoutedEventArgs e)
    {
        if (sender is System.Windows.Controls.Button { Tag: string command })
        {
            SendTestInput(command);
        }
    }

    /// <summary>
    /// The escape hatch for the sticky tiers. Typing FACE MUSIC or FACE
    /// PLAYING by hand leaves that tier set on Core until something clears
    /// it, and this app's own _mediaFaceActive/_gameFaceActive tracking has
    /// no idea it happened — so nothing would ever clear it. IDLE (the plain
    /// form) clears both lower tiers at once, and NEUTRAL releases the
    /// foreground one; see PROTOCOL.md's FACE priority notes.
    /// </summary>
    /// <summary>
    /// Makes the next Pensamentos slot due right now. Hold conditions still
    /// apply, so the status says which one is blocking it, if any — that's
    /// the part worth seeing when testing.
    /// </summary>
    private void TestePensamento_Click(object sender, RoutedEventArgs e)
    {
        bool connected = _connection.IsConnected;
        string? hold = ThoughtHoldReason(connected);
        if (hold != null && hold != "notificação recente")
        {
            ShowTestStatus($"Pensamento segurado: {hold}.");
            return;
        }

        DateTime now = DateTime.Now;
        Thought? thought = _thoughtDirector.Pick(BuildThoughtContext(now));
        if (thought == null)
        {
            ShowTestStatus("Nenhuma fonte tinha pensamento agora.");
            return;
        }
        SpeakThought(thought, now);
        _thoughtScheduler.ScheduleNext(now);
        ShowTestStatus($"Pensamento ({thought.Source}): {thought.Text}");
    }

    /// <summary>
    /// Modo teste: announces the next visible satellite pass right away,
    /// even if it's hours off, so the text can be checked on the device.
    /// </summary>
    private void TesteSatelite_Click(object sender, RoutedEventArgs e)
    {
        if (!_connection.IsConnected)
        {
            ShowTestStatus("Sem conexão com o Peemo.");
            return;
        }

        (Thought? thought, string? why) = _spaceMessages.ForceNextPass(DateTime.Now);
        if (thought == null)
        {
            ShowTestStatus($"Sem passagem pra anunciar: {why}.");
            return;
        }
        // Sent directly rather than via SpeakThought: a test shouldn't use
        // up the real one-space-thought-a-day allowance in the history.
        SendNotification($"NOTIFY {thought.Face} {thought.Text}");
        ShowTestStatus($"Satélite: {thought.Text}");
    }

    private void TesteLimpar_Click(object sender, RoutedEventArgs e)
    {
        if (!_connection.IsConnected)
        {
            ShowTestStatus("Sem conexão com o Peemo.");
            return;
        }

        _connection.SendCommand("FACE NEUTRAL");
        _connection.SendCommand("FACE IDLE");
        _connection.SendCommand("MSG ");
        ShowTestStatus("Estado limpo (FACE NEUTRAL + FACE IDLE + MSG vazio).");
    }

    /// <summary>
    /// Enter sends; Up/Down walks the history, which is what makes repeating
    /// a command with small variations bearable.
    /// </summary>
    private void TesteComandoTextBox_KeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == Key.Enter)
        {
            SendTestInput(TesteComandoTextBox.Text);
            TesteComandoTextBox.Clear();
            e.Handled = true;
            return;
        }

        if (_testCommandHistory.Count == 0)
        {
            return;
        }

        if (e.Key == Key.Up)
        {
            _testHistoryIndex = _testHistoryIndex < 0
                ? _testCommandHistory.Count - 1
                : Math.Max(0, _testHistoryIndex - 1);
        }
        else if (e.Key == Key.Down)
        {
            if (_testHistoryIndex < 0)
            {
                return;
            }
            _testHistoryIndex++;
            if (_testHistoryIndex >= _testCommandHistory.Count)
            {
                // Walked off the newest entry: back to an empty prompt.
                _testHistoryIndex = -1;
                TesteComandoTextBox.Clear();
                e.Handled = true;
                return;
            }
        }
        else
        {
            return;
        }

        TesteComandoTextBox.Text = _testCommandHistory[_testHistoryIndex];
        TesteComandoTextBox.CaretIndex = TesteComandoTextBox.Text.Length;
        e.Handled = true;
    }

    private void SaveButton_Click(object sender, RoutedEventArgs e)
    {
        // Load-then-mutate rather than constructing a fresh SenderSettings:
        // this button only owns the checkbox/provider fields below, and must
        // not stomp fields other windows own (e.g. Theme/connection settings
        // from SettingsWindow) with their defaults.
        SenderSettings settings = SenderSettings.Load();
        settings.HoraEnabled = HoraCheckBox.IsChecked == true;
        settings.ClimaEnabled = ClimaCheckBox.IsChecked == true;
        settings.PausaEnabled = PausaCheckBox.IsChecked == true;
        if (TryParseTime(PausaManhaTextBox.Text, out _))
        {
            settings.PausaManha = PausaManhaTextBox.Text.Trim();
        }
        if (TryParseTime(PausaTardeTextBox.Text, out _))
        {
            settings.PausaTarde = PausaTardeTextBox.Text.Trim();
        }
        settings.RelatorioEnabled = RelatorioCheckBox.IsChecked == true;
        if (TryParseTime(RelatorioHoraTextBox.Text, out _))
        {
            settings.RelatorioHora = RelatorioHoraTextBox.Text.Trim();
        }
        settings.PensamentosIaProvider = (PensamentosIaComboBox.SelectedItem as ComboBoxItem)?.Content as string ?? "Claude";
        settings.MidiaEnabled = MediaCheckBox.IsChecked == true;
        settings.JogosEnabled = GameCheckBox.IsChecked == true;
        settings.NotificationsEnabled = NotificationsCheckBox.IsChecked == true;
        settings.BuildEnabled = BuildCheckBox.IsChecked == true;
        settings.AlertasDesempenhoEnabled = ResourceAlertCheckBox.IsChecked == true;
        settings.SonsEnabled = SonsCheckBox.IsChecked == true;
        settings.ScanlinesEnabled = ScanlinesCheckBox.IsChecked == true;
        // Carried through rather than read off the UI: the address isn't
        // typed any more, and the sweep already writes it here the moment it
        // finds Peemo (see PersistDiscoveredAddress). This only matters for not
        // wiping it when the user saves the rest of the checklist.
        if (_coreHost != null)
        {
            settings.TcpHost = _coreHost;
            settings.TcpPort = _corePort;
        }

        settings.Save();

        // Configurações Gerais and Trabalho each have their own save button
        // (both save everything), so the feedback goes on whichever was clicked.
        var button = (System.Windows.Controls.Button)sender;
        string original = button.Content as string ?? "Salvar configurações";
        button.Content = "Salvo!";
        var resetTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1.5) };
        resetTimer.Tick += (_, _) =>
        {
            button.Content = original;
            resetTimer.Stop();
        };
        resetTimer.Start();
    }

    /// <summary>
    /// Replays whatever was saved last time: reconnects to Core, then
    /// re-checks each checkbox that was on (which fires the same handlers a
    /// manual click would, so the monitors actually start — no separate
    /// "apply settings" code path to keep in sync with the checkbox logic).
    /// </summary>
    private void RestoreSettings()
    {
        SenderSettings settings = SenderSettings.Load();

        // The saved address is loaded for display and for SaveSettings to
        // carry through, but is deliberately NOT connected to: every launch
        // starts with a fresh sweep instead. Between one run and the next the
        // app may have been closed for days — long enough for Peemo to have
        // been given a different address, and for its old one to have been
        // handed to some other device. Asking the network beats trusting a
        // note from last time, and it costs ~2.5s once at startup.
        _coreHost = string.IsNullOrWhiteSpace(settings.TcpHost) ? null : settings.TcpHost;
        _corePort = settings.TcpPort > 0 ? settings.TcpPort : PeemoDiscovery.DefaultPort;
        // The mode the switch was left on. WiFi starts with a fresh sweep (see
        // above); USB starts looking for the cable right away.
        _linkMode = string.Equals(settings.ConnectionMode, "Usb", StringComparison.OrdinalIgnoreCase) ? LinkMode.Usb : LinkMode.Wifi;
        ConnectionModeComboBox.SelectedIndex = _linkMode == LinkMode.Usb ? 1 : 0;
        _linkModeInitializing = false;
        if (_linkMode == LinkMode.Usb)
        {
            StartConnectionForMode();
        }
        else
        {
            StartNetworkSweep(trustPreviousAddress: false);
        }
        UpdateConnectionStatus();

        foreach (ComboBoxItem item in PensamentosIaComboBox.Items)
        {
            if ((string)item.Content == settings.PensamentosIaProvider)
            {
                PensamentosIaComboBox.SelectedItem = item;
                break;
            }
        }

        HoraCheckBox.IsChecked = settings.HoraEnabled;
        ClimaCheckBox.IsChecked = settings.ClimaEnabled;
        // Text set before IsChecked — PausaCheckBox_CheckedChanged reads
        // straight from these TextBoxes when it fires below.
        PausaManhaTextBox.Text = settings.PausaManha;
        PausaTardeTextBox.Text = settings.PausaTarde;
        PausaCheckBox.IsChecked = settings.PausaEnabled;
        RelatorioHoraTextBox.Text = settings.RelatorioHora;
        RelatorioCheckBox.IsChecked = settings.RelatorioEnabled;
        MediaCheckBox.IsChecked = settings.MidiaEnabled;
        GameCheckBox.IsChecked = settings.JogosEnabled;
        NotificationsCheckBox.IsChecked = settings.NotificationsEnabled;
        BuildCheckBox.IsChecked = settings.BuildEnabled;
        ResourceAlertCheckBox.IsChecked = settings.AlertasDesempenhoEnabled;
        SonsCheckBox.IsChecked = settings.SonsEnabled;
        ScanlinesCheckBox.IsChecked = settings.ScanlinesEnabled;

        if (settings.TestModeUnlocked)
        {
            ShowTestMode();
        }

        ClassicColorComboBox.ItemsSource = ThemeManager.AvailableClassicColors;
        SyncClassicColorComboBoxSelection(settings);

        TemaComboBox.ItemsSource = ThemeManager.Available;
        SyncTemaComboBoxSelection(settings);

        LoadGbaRomList(settings.GbaRecentRoms);

        RefreshAiThoughtsInstallUi();
        // Either AI bridge installed means the listener is needed — whichever
        // provider the ComboBox happens to be showing.
        if (AiProviders.Any(p => p.IsInstalled()))
        {
            StartAiThoughtsListener();
        }
    }

    private void SetupTrayIcon()
    {
        _trayIcon = new Forms.NotifyIcon
        {
            Icon = CreateTrayIcon(),
            Visible = true,
            Text = "Peemo",
        };
        _trayIcon.DoubleClick += (_, _) => ShowFromTray();
        _trayIcon.MouseClick += (_, e) =>
        {
            if (e.Button == Forms.MouseButtons.Left)
            {
                ShowFromTray();
            }
        };

        var menu = new Forms.ContextMenuStrip();
        menu.Items.Add("Abrir", null, (_, _) => ShowFromTray());
        menu.Items.Add(new Forms.ToolStripSeparator());
        menu.Items.Add("Sair", null, (_, _) => ExitApplication());
        _trayIcon.ContextMenuStrip = menu;
    }

    private void ShowFromTray()
    {
        Show();
        WindowState = WindowState.Normal;
        Activate();

        // WPF's default keyboard-focus-follows-into-view behavior can auto-scroll
        // the ScrollViewer to whichever control ends up focused on show (e.g. the
        // first checkbox), clipping the logo at the top — force it back to the
        // top explicitly every time the window is (re)shown.
        RootScrollViewer.ScrollToTop();
        TrabalhoScrollViewer.ScrollToTop();
    }

    /// <summary>
    /// Extra time (beyond however long the farewell text takes to type
    /// itself in — see CoreTypingCharIntervalMs) to actually hold the
    /// connection open before disconnecting, so there's a moment to read
    /// the line rather than disconnecting the instant it finishes typing.
    /// </summary>
    private const int FarewellReadMarginMs = 1200;

    /// <summary>
    /// Sends a time-of-day goodbye (see GreetingMessages.ForDisconnect) and
    /// blocks long enough for it to actually show before the caller tears
    /// the connection down. Blocking matters specifically on real hardware:
    /// the instant the TCP link drops, Core falls back to its own "Peemo
    /// Configurado" waiting screen (see BrobotCore/src/main.cpp's
    /// pcConnected check), so without this pause the farewell would be
    /// visible for at most a frame, if at all. No-op if Peemo isn't even
    /// connected right now — there's nothing to say goodbye to.
    /// </summary>
    private void SendFarewellAndWait()
    {
        if (!_connection.IsConnected)
        {
            return;
        }
        (string face, string text) = GreetingMessages.ForDisconnect(DateTime.Now);
        SendNotification($"NOTIFY {face} {text}");
        System.Threading.Thread.Sleep(text.Length * CoreTypingCharIntervalMs + FarewellReadMarginMs);
    }

    /// <summary>
    /// Called from App.OnSessionEnding when Windows is logging off or
    /// shutting down — the one termination path ExitApplication() never
    /// sees, since nobody clicked "Sair". Same farewell, same blocking
    /// wait; Windows allows a few seconds here before forcing the process
    /// closed, and FarewellReadMarginMs plus a short line's typing time
    /// comfortably fits inside that.
    /// </summary>
    internal void SendFarewellForShutdown() => SendFarewellAndWait();

    private void ExitApplication()
    {
        SendFarewellAndWait();
        _trayIcon!.Visible = false;
        _trayIcon.Dispose();
        _mediaMonitor?.Dispose();
        _notificationMonitor?.Dispose();
        _teamsWatcher?.Dispose();
        foreach (LiveCallMonitor monitor in _liveCallMonitors)
        {
            monitor.Dispose();
        }
        _gradleBuildMonitor?.Dispose();
        _msBuildProcessMonitor?.Dispose();
        _agendaTracker.Dispose();
        _gameMonitor?.Dispose();
        _statsMonitor?.Dispose();
        _resourceAlertMonitor?.Dispose();
        _weatherMonitor?.Dispose();
        _aiThoughtsListener?.Dispose();
        // A system-wide keyboard hook must not outlive the process that
        // installed it — dispose it before _connection so any commands it
        // fires mid-teardown still go out rather than throwing.
        _pongHook?.Dispose();
        _pongStartTimer?.Stop();
        _rpgHook?.Dispose();
        _rpgStartTimer?.Stop();
        _gbaStreamTimer?.Stop();
        _gbaLiveSession?.Stop();
        _gbaHook?.Dispose();
        _clockTimer?.Stop();
        _breakTimer?.Stop();
        _reportTimer?.Stop();
        _youTubeFocusTimer?.Stop();
        _socialMediaTimer?.Stop();
        _reportHotkey.Dispose();
        _lightHotkey?.Dispose();
        _connectionStatusTimer.Stop();
        // A sweep in flight holds up to MaxConcurrentProbes sockets open;
        // cancelling lets them close instead of lingering past shutdown.
        CancelNetworkSweep();
        _connection.Dispose();
        System.Windows.Application.Current.Shutdown();
    }

    /// <summary>Builds the tray icon from src/peemo-b.png (a "Peemo" wordmark on black) at runtime, scaled to the small size a tray icon actually needs.</summary>
    private static Drawing.Icon CreateTrayIcon()
    {
        var uri = new Uri("pack://application:,,,/Brobot.Sender;component/src/peemo-b.png");
        using System.IO.Stream resourceStream = System.Windows.Application.GetResourceStream(uri)!.Stream;
        using Drawing.Image source = Drawing.Image.FromStream(resourceStream);

        using var bitmap = new Drawing.Bitmap(32, 32);
        using (var g = Drawing.Graphics.FromImage(bitmap))
        {
            g.InterpolationMode = Drawing.Drawing2D.InterpolationMode.HighQualityBicubic;
            g.DrawImage(source, 0, 0, 32, 32);
        }

        nint hIcon = bitmap.GetHicon();
        return Drawing.Icon.FromHandle(hIcon);
    }
}
