#include "RecordVideoInput.h"
#include "../video/ExportVideoMix.h"
#include "../video/CreateVideoTrack.h"
#include "commands/AudacityCommand.h"
#include "commands/LoadCommands.h"
#include "AudioIO.h"
#include "CommandContext.h"
#include "CommonCommandFlags.h"
#include "TempDirectory.h"
#include "MenuRegistry.h"
#include "ProjectWindow.h"
#include "SettingsVisitor.h"
#include "ViewInfo.h"
#include "commands/CommandDispatch.h"
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/datetime.h>
#include <wx/dialog.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/file.h>
#include <wx/utils.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/stdpaths.h>
#ifdef _WIN32
#include <wx/msw/wrapwin.h>
#else
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <X11/extensions/Xrandr.h>
#include <libportal/portal.h>
#include <cerrno>
#include <fcntl.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <system_error>

namespace VideoRecording {
namespace {
namespace fs = std::filesystem;
std::string Utf8(const wxString &value) {
   const auto bytes = value.ToUTF8(); return {bytes.data(), bytes.length()};
}
struct DisplaySource { std::wstring id; ScreenRegion region; bool primary; };
#ifndef _WIN32
struct LinuxWaylandScreenShare {
   XdpPortal *portal{};
   XdpSession *session{};
   GMainLoop *loop{};
   GError *error{};
   bool started{};
   wxFile input;
   pid_t producer{-1};

   ~LinuxWaylandScreenShare() {
      input.Close();
      if (producer > 0) {
         ::kill(producer, SIGKILL);
         int status{};
         while (::waitpid(producer, &status, 0) < 0 && errno == EINTR) {}
      }
      if (session) xdp_session_close(session);
      g_clear_object(&session);
      g_clear_object(&portal);
      g_clear_error(&error);
      if (loop) g_main_loop_unref(loop);
   }
};

void HandleLinuxWaylandScreenShareReply(GObject *source, GAsyncResult *reply, gpointer userData) {
   auto &share = *static_cast<LinuxWaylandScreenShare *>(userData);
   if (XDP_IS_PORTAL(source))
      share.session = xdp_portal_create_screencast_session_finish(XDP_PORTAL(source), reply, &share.error);
   else
      share.started = xdp_session_start_finish(XDP_SESSION(source), reply, &share.error);
   g_main_loop_quit(share.loop);
}

bool RequestLinuxWaylandScreenShare(LinuxWaylandScreenShare &share, bool includePointer) {
   constexpr char launcher[]{"/usr/bin/gst-launch-1.0"};
   if (::access(launcher, X_OK) != 0)
      throw std::runtime_error("Wayland screen recording requires GStreamer and its PipeWire plugin.");
   share.portal = xdp_portal_new();
   if (!share.portal)
      throw std::runtime_error("Could not connect to the desktop screen-sharing portal.");
   share.loop = g_main_loop_new(nullptr, FALSE);

   {
      // Keep processing GTK events for Ubuntu's picker, while preventing
      // another command from modifying the project during the request.
      wxWindowDisabler disableEditor;
      xdp_portal_create_screencast_session(share.portal,
         static_cast<XdpOutputType>(XDP_OUTPUT_MONITOR | XDP_OUTPUT_WINDOW),
         XDP_SCREENCAST_FLAG_NONE, includePointer ? XDP_CURSOR_MODE_EMBEDDED : XDP_CURSOR_MODE_HIDDEN,
         XDP_PERSIST_MODE_NONE, nullptr, nullptr, HandleLinuxWaylandScreenShareReply, &share);
      g_main_loop_run(share.loop);
      if (share.session) {
         xdp_session_start(share.session, nullptr, nullptr, HandleLinuxWaylandScreenShareReply, &share);
         g_main_loop_run(share.loop);
      }
   }
   if (!share.started) {
      if (g_error_matches(share.error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) return false;
      const auto detail = share.error ? share.error->message : "the portal returned no session";
      throw std::runtime_error(std::string{"Could not start Wayland screen sharing: "} + detail);
   }
   auto *streams = xdp_session_get_streams(share.session);
   if (!streams || g_variant_n_children(streams) != 1)
      throw std::runtime_error("The desktop did not provide exactly one recording source.");
   guint32 node{};
   g_variant_get_child(streams, 0, "(u@a{sv})", &node, nullptr);
   const auto descriptor = xdp_session_open_pipewire_remote(share.session);
   if (descriptor < 0)
      throw std::runtime_error("The desktop did not provide a PipeWire connection.");
   wxFile remote{descriptor};
   int pipe[2];
   if (::pipe2(pipe, O_CLOEXEC) != 0)
      throw std::system_error(errno, std::generic_category(), "Creating the Wayland recording pipe");
   share.input.Attach(pipe[0]);
   wxFile writer{pipe[1]};

   // GStreamer owns the writer in a child process, so FFmpeg sees EOF if
   // capture fails or the desktop closes the stream. No capture data goes
   // through the filesystem, and the PipeWire connection is not inherited
   // by the shared FFmpeg recorder.
   const auto source = "path=" + std::to_string(node);
   const char *arguments[]{launcher, "-q", "pipewiresrc", "fd=4", source.c_str(),
      "do-timestamp=true", "keepalive-time=33", "!", "videoconvert", "!",
      "video/x-raw,format=I420", "!", "matroskamux", "streamable=true",
      "min-cluster-duration=0", "!", "fdsink", "fd=3", "sync=false", nullptr};
   const auto parent = ::getpid();
   const int outputFd = writer.fd(), remoteFd = remote.fd();
   share.producer = ::fork();
   if (share.producer < 0)
      throw std::system_error(errno, std::generic_category(), "Starting Wayland screen capture");
   if (share.producer == 0) {
      if (::prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || ::getppid() != parent) ::_exit(126);
      const int output = ::fcntl(outputFd, F_DUPFD_CLOEXEC, 5);
      const int connection = ::fcntl(remoteFd, F_DUPFD_CLOEXEC, 5);
      if (output < 0 || connection < 0 || ::dup2(output, 3) < 0 || ::dup2(connection, 4) < 0 ||
          ::close_range(5, ~0U, 0) != 0) ::_exit(126);
      ::execv(launcher, const_cast<char *const *>(arguments));
      ::_exit(127);
   }
   return true;
}
#endif

std::vector<DisplaySource> DisplaySources(bool &usesWayland) {
   usesWayland = false;
   std::vector<DisplaySource> result;
#ifdef _WIN32
   // GDI capture consumes physical pixels. Ask under a per-monitor DPI context
   // rather than feeding scaled wx coordinates to FFmpeg on mixed-DPI desktops.
   const auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
   const auto callback = [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
      MONITORINFOEXW info{}; info.cbSize = sizeof(info);
      if (!GetMonitorInfoW(monitor, &info)) return FALSE;
      auto &list = *reinterpret_cast<std::vector<DisplaySource>*>(data);
      list.push_back({info.szDevice, {info.rcMonitor.left, info.rcMonitor.top,
         info.rcMonitor.right-info.rcMonitor.left, info.rcMonitor.bottom-info.rcMonitor.top},
         bool(info.dwFlags & MONITORINFOF_PRIMARY)});
      return TRUE;
   };
   const auto succeeded = EnumDisplayMonitors(nullptr, nullptr, callback, reinterpret_cast<LPARAM>(&result));
   if (previous) SetThreadDpiAwarenessContext(previous);
   if (!succeeded) throw std::runtime_error("Windows could not list recording displays.");
#else
   // XWayland can capture the editor's own window. Its root window does not
   // represent the Wayland desktop, so do not offer it as a screen source.
   wxString desktopSession, waylandDisplay;
   wxGetEnv("XDG_SESSION_TYPE", &desktopSession);
   wxGetEnv("WAYLAND_DISPLAY", &waylandDisplay);
   usesWayland = desktopSession == "wayland" || (desktopSession.empty() && !waylandDisplay.empty());
   if (usesWayland) return result;
   auto *display = gdk_display_get_default();
   if (!display) return result;
#if GTK_MAJOR_VERSION >= 3
   if (!GDK_IS_X11_DISPLAY(display)) return result;
#endif
   auto *xDisplay = GDK_DISPLAY_XDISPLAY(display);
   int major{}, minor{}, count{};
   if (!XRRQueryVersion(xDisplay, &major, &minor) || (major == 1 && minor < 5))
      return result;
   // XRandR reports physical pixels directly, including on a scaled desktop.
   const std::unique_ptr<XRRMonitorInfo, decltype(&XRRFreeMonitors)> monitors{
      XRRGetMonitors(xDisplay, DefaultRootWindow(xDisplay), True, &count), XRRFreeMonitors};
   for (int index = 0; monitors && index < count; ++index) {
      const auto &monitor = monitors.get()[index];
      if (monitor.width <= 0 || monitor.height <= 0) continue;
      result.push_back({L"X11 " + std::to_wstring(monitor.name),
         {monitor.x, monitor.y, monitor.width, monitor.height}, bool(monitor.primary)});
   }
#endif
   return result;
}

bool IsPrivateGeneratedInput(const RecordingOptions &options) {
   wxString enabled;
   if (!wxGetEnv("AUTOPSY_TEST_VIDEO_RECORDING_INPUT", &enabled) || enabled != "generated") return false;
   const auto audio = fs::canonical(fs::u8path(Utf8(TempDirectory::TempDir())));
   std::ifstream marker{audio.parent_path() / "_owner", std::ios::binary};
   std::string signature{std::istreambuf_iterator<char>{marker}, {}};
   if (audio.filename() != "_audio_temp" || signature != "AuTopsy behavior tests 1") return false;
   const auto relative = fs::weakly_canonical(options.destination).lexically_relative(audio.parent_path());
   return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
}

// All choices are frozen before capture; the selected display must still exist
// under the same identity when Apply runs. No disconnected-display fallback.
class RecordVideoCommand final : public AudacityCommand {
   wxString mFilename, mSource{"Webcam"}, mCamera, mAudio, mDisplay, mQuality{"720p"};
   double mDuration{}, mFrameRate{30};
   bool mPointer{true}, mGeneratedAudio{true};
public:
   static const ComponentInterfaceSymbol Symbol;
   ComponentInterfaceSymbol GetSymbol() const override { return Symbol; }
   TranslatableString GetDescription() const override
   { return XO("Record a camera or screen into new linked video and audio clips at the cursor."); }
   template<bool Const> bool Settings(SettingsVisitorBase<Const> &v) {
      v.Define(mFilename, wxT("Filename"), wxString{});
      v.Define(mSource, wxT("Source"), wxString{"Webcam"});
      v.Define(mCamera, wxT("Camera"), wxString{}); v.Define(mAudio, wxT("Audio"), wxString{});
      v.Define(mDisplay, wxT("Display"), wxString{}); v.Define(mQuality, wxT("Quality"), wxString{"720p"});
      v.Define(mDuration, wxT("Duration"), 0.0, std::numeric_limits<double>::lowest(), std::numeric_limits<double>::max());
      v.Define(mFrameRate, wxT("FrameRate"), 30.0, std::numeric_limits<double>::lowest(), std::numeric_limits<double>::max());
      v.Define(mPointer, wxT("Pointer"), true); v.Define(mGeneratedAudio, wxT("GeneratedAudio"), true);
      return true;
   }
   bool VisitSettings(SettingsVisitor &v) override { return Settings(v); }
   bool VisitSettings(ConstSettingsVisitor &v) override { return Settings(v); }
   bool PromptUser(AudacityProject &project) override {
      auto &parent = ProjectWindow::Get(project);
      try {
         std::string listing;
#ifdef _WIN32
         if (!VideoExport::RunBundledVideoTool({"-hide_banner", "-sources", "dshow"}, &parent,
             _("Record Video"), _("Reading cameras and audio inputs..."), &listing,
             VideoExport::VideoTool::Encoder, 512*1024)) return false;
         const auto devices = ReadCaptureDeviceList(listing);
#else
         std::vector<CaptureDevice> devices;
         for (const auto *format : {"v4l2", "pulse"}) {
            if (!VideoExport::RunBundledVideoTool({"-hide_banner", "-sources", format}, &parent,
                _("Record Video"), _("Reading cameras and audio inputs..."), &listing,
                VideoExport::VideoTool::Encoder, 512*1024)) return false;
            auto entries = ReadCaptureDeviceList(listing);
            devices.insert(devices.end(), entries.begin(), entries.end());
         }
#endif
         bool usesWayland{};
         const auto displays = DisplaySources(usesWayland);
         std::vector<std::string> cameras, microphones;
         wxDialog dialog{&parent, wxID_ANY, _("Record Video"), wxDefaultPosition, wxDefaultSize,
            wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER};
         auto *outer = new wxBoxSizer(wxVERTICAL);
         auto *grid = new wxFlexGridSizer(2, 8, 12); grid->AddGrowableCol(1);
         const auto choice = [&](const wxString &label) {
            grid->Add(new wxStaticText{&dialog, wxID_ANY, label}, 0, wxALIGN_CENTER_VERTICAL);
            auto *control = new wxChoice{&dialog, wxID_ANY}; grid->Add(control, 1, wxEXPAND); return control;
         };
         auto *source = choice(_("Source"));
         source->Append(_("Webcam"));
         source->Append(usesWayland ? _("Screen or window") : _("Screen"));
         source->Append(_("AuTopsy window"));
         source->SetSelection(0);
         auto *camera = choice(_("Camera")); auto *display = choice(_("Display"));
         auto *audio = choice(_("Audio input")); audio->Append(_("No audio")); audio->SetSelection(0);
         for (const auto &device : devices) {
            if (device.IsCameraCandidate()) { cameras.push_back(device.identifier); camera->Append(wxString::FromUTF8(device.label)); }
            if (device.kind == DeviceKind::Audio) { microphones.push_back(device.identifier); audio->Append(wxString::FromUTF8(device.label)); }
         }
         if (!cameras.empty()) camera->SetSelection(0);
         for (const auto &item : displays) {
            const auto label = wxString{item.id} + wxString::Format(" (%d x %d)", item.region.width, item.region.height);
            display->Append(label + (item.primary ? _(" â€” main display") : wxString{}));
         }
         if (!displays.empty()) display->SetSelection(0);
         auto *quality = choice(_("Maximum picture size"));
         quality->Append("720p"); quality->Append("1080p"); quality->Append(_("Original")); quality->SetSelection(0);
         auto *fps = choice(_("Frames per second"));
         for (const auto *value : {"24", "25", "30", "60"}) fps->Append(value);
         fps->SetSelection(2);
         grid->Add(new wxStaticText{&dialog, wxID_ANY, _("Duration in seconds (0 = until stopped)")}, 0, wxALIGN_CENTER_VERTICAL);
         auto *duration = new wxSpinCtrl{&dialog, wxID_ANY}; duration->SetRange(0, 86400); grid->Add(duration, 1, wxEXPAND);
         auto *pointer = new wxCheckBox{&dialog, wxID_ANY, _("Include mouse pointer in screen recording")}; pointer->SetValue(true);
         const auto enable = [&] { camera->Enable(source->GetSelection() == 0); display->Enable(!usesWayland && source->GetSelection() == 1); pointer->Enable(source->GetSelection() != 0); };
         source->Bind(wxEVT_CHOICE, [&](wxCommandEvent &) { enable(); }); enable();
         outer->Add(grid, 1, wxEXPAND | wxALL, 14); outer->Add(pointer, 0, wxLEFT | wxRIGHT | wxBOTTOM, 14);
         auto *note = new wxStaticText{&dialog, wxID_ANY,
            _("The recording is saved to a new media file, then added at the cursor.\nChoose a microphone or a listed loopback input to capture audio.\nStop and Add finishes recording. Existing files will not be overwritten.")};
         outer->Add(note, 0, wxLEFT | wxRIGHT | wxBOTTOM, 14);
         outer->Add(dialog.CreateButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, 12);
         dialog.FindWindow(wxID_OK)->SetLabel(_("Choose File and Record..."));
         dialog.SetSizerAndFit(outer); dialog.SetMinSize(dialog.GetSize()); dialog.CentreOnParent();
         if (dialog.ShowModal() != wxID_OK) return false;
         const int selected = source->GetSelection();
         mSource = selected == 0 ? "Webcam" : selected == 1 ? "Screen" : "AuTopsyWindow";
         if (selected == 0) {
            if (camera->GetSelection() == wxNOT_FOUND) throw std::runtime_error("No camera is available. Choose screen recording or connect a camera.");
            mCamera = wxString::FromUTF8(cameras.at(camera->GetSelection()));
         }
         if (selected == 1 && !usesWayland) {
            if (display->GetSelection() == wxNOT_FOUND)
               throw std::runtime_error("No recording display is available.");
            mDisplay = displays.at(display->GetSelection()).id;
         }
         mAudio = audio->GetSelection() > 0 ? wxString::FromUTF8(microphones.at(audio->GetSelection()-1)) : wxString{};
         mQuality = quality->GetSelection() == 0 ? "720p" : quality->GetSelection() == 1 ? "1080p" : "Original";
         fps->GetStringSelection().ToDouble(&mFrameRate); mDuration = duration->GetValue(); mPointer = pointer->GetValue();
         wxFileDialog file{&parent, _("Save Recording To a New File"), wxStandardPaths::Get().GetDocumentsDir(),
            "AuTopsy Recording " + wxDateTime::Now().Format("%Y-%m-%d %H-%M-%S") + ".mkv",
            _("Matroska video (*.mkv)|*.mkv|MP4 video (*.mp4)|*.mp4"), wxFD_SAVE};
         if (file.ShowModal() != wxID_OK) return false;
         mFilename = file.GetPath(); return true;
      }
      catch (const std::exception &error) { wxMessageBox(wxString::FromUTF8(error.what()), _("Record Video"), wxOK | wxICON_ERROR, &parent); return false; }
   }
   bool Apply(const CommandContext &context) override {
      try {
         RecordingOptions options;
         options.destination = fs::u8path(Utf8(mFilename));
#ifndef _WIN32
         options.backend = CaptureBackend::Linux;
         auto *display = gdk_display_get_default();
#if GTK_MAJOR_VERSION >= 3
         const bool x11 = display && GDK_IS_X11_DISPLAY(display);
#else
         const bool x11 = display != nullptr;
#endif
         if (x11) options.x11Display = gdk_display_get_name(display);
#endif
         options.projectStart = ViewInfo::Get(context.project).selectedRegion.t0();
         options.camera = Utf8(mCamera); options.audio = Utf8(mAudio);
         options.duration = mDuration; options.frameRate = mFrameRate; options.includePointer = mPointer;
         options.generatedAudio = mGeneratedAudio;
         if (mQuality == "1080p") { options.maximumWidth = 1920; options.maximumHeight = 1080; }
         else if (mQuality == "Original") options.maximumWidth = options.maximumHeight = 0;
         else if (mQuality != "720p") throw std::invalid_argument("Choose 720p, 1080p or Original recording quality.");
         if (mSource == "Webcam") options.source = SourceKind::Webcam;
         else if (mSource == "Screen") {
            bool usesWayland{};
            const auto displays = DisplaySources(usesWayland);
            options.source = SourceKind::Screen;
            if (usesWayland)
               options.backend = CaptureBackend::LinuxWayland;
            else {
               bool found{};
               for (const auto &display : displays) if (display.id == mDisplay.ToStdWstring()) { options.region = display.region; found = true; break; }
               if (!found) throw std::runtime_error("The selected recording display is unavailable. Choose a display again.");
            }
         }
         else if (mSource == "AuTopsyWindow") {
            options.source = SourceKind::Window;
#ifdef _WIN32
            options.window = reinterpret_cast<uintptr_t>(ProjectWindow::Get(context.project).GetHandle());
#else
            if (!x11) throw std::runtime_error("This recording requires an X11 desktop session.");
            auto *window = gtk_widget_get_window(ProjectWindow::Get(context.project).GetHandle());
            if (!window) throw std::runtime_error("The selected recording window is unavailable.");
            options.window = GDK_WINDOW_XID(window);
#endif
         }
         else if (mSource == "GeneratedTest") options.source = SourceKind::GeneratedTest;
         else throw std::invalid_argument("Choose Webcam, Screen or AuTopsyWindow recording.");
         return RecordVideoAtCursor(context.project, options);
      }
      catch (const std::exception &error) { context.Error(wxString::FromUTF8(error.what())); return false; }
   }
};
const ComponentInterfaceSymbol RecordVideoCommand::Symbol{XO("RecordVideo")};
BuiltinCommandsModule::Registration<RecordVideoCommand> sRecordVideoCommand;
MenuRegistry::AttachedItem sRecordVideoMenu{
   MenuRegistry::Command("RecordVideo", XXO("Record &Video..."), CommandDispatch::OnAudacityCommand, AudioIONotBusyFlag()),
   wxT("Transport/Basic/Record")
};
}

bool RecordVideoAtCursor(AudacityProject &project, const RecordingOptions &options) {
   if (AudioIO::Get()->IsBusy()) throw std::runtime_error("Stop playback or recording before starting video recording.");
   const auto args = PrepareVideoRecordingArguments(options,
      options.source == SourceKind::GeneratedTest && IsPrivateGeneratedInput(options));
   std::vector<wxString> native; for (const auto &argument : args) native.push_back(wxString::FromUTF8(argument));
   {
      int captureInput = -1;
#ifndef _WIN32
      LinuxWaylandScreenShare share;
      if (options.backend == CaptureBackend::LinuxWayland) {
         if (!RequestLinuxWaylandScreenShare(share, options.includePointer)) return false;
         captureInput = share.input.fd();
      }
#endif
      VideoExport::RecordVideoToFile(native, wxString{options.destination.native()},
         &ProjectWindow::Get(project), captureInput);
   }
   // A failed import keeps the completed user recording. No temporary recovery
   // project, hidden media directory or second Undo transaction is produced.
   return VideoTimeline::ImportRecordedVideoAtCursor(project, wxString{options.destination.native()}, options.projectStart);
}
}
