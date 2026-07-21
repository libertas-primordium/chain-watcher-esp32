use std::fs;

use chain_watcher_flasher::{
    BackendWorker, CloseDisposition, DeveloperGate, FlasherMode, GuiState, OperationStatus,
    WorkerEvent, WorkerRequestError,
};
use chain_watcher_flasher_backend::{
    EspflashBackend, FlashBackend, FlashStage, MockFlashBackend, PermissionState,
};
use clap::Parser;
use eframe::egui;

#[derive(Debug, Parser)]
#[command(
    name = "chain-watcher-flasher",
    version,
    about = "Linux desktop flasher for Chain Watcher ESP32"
)]
struct Args {
    /// Use a deterministic fake serial device and flash backend.
    #[arg(long)]
    mock: bool,
    /// Preselect a local merged .bin in Developer Mode.
    #[arg(long)]
    demo_image: Option<String>,
}

fn main() -> eframe::Result {
    if running_as_root() {
        eprintln!(
            "Chain Watcher Flasher must not run as root. Review serial group/udev guidance instead."
        );
        std::process::exit(2);
    }

    let args = Args::parse();
    let backend: Box<dyn FlashBackend> = if args.mock {
        Box::new(MockFlashBackend::default())
    } else {
        Box::new(EspflashBackend::new())
    };
    let options = eframe::NativeOptions {
        renderer: eframe::Renderer::Wgpu,
        viewport: egui::ViewportBuilder::default()
            .with_inner_size([800.0, 680.0])
            .with_min_inner_size([640.0, 520.0]),
        ..eframe::NativeOptions::default()
    };
    eframe::run_native(
        "Chain Watcher Flasher",
        options,
        Box::new(move |_creation_context| {
            Ok(Box::new(FlasherApp::new(
                backend,
                args.mock,
                args.demo_image,
            )))
        }),
    )
}

fn running_as_root() -> bool {
    // SAFETY: geteuid has no preconditions and does not dereference pointers.
    unsafe { libc::geteuid() == 0 }
}

struct FlasherApp {
    state: GuiState,
    worker: BackendWorker,
    mock_mode: bool,
    support_save_message: Option<String>,
    session_cleanup_pending: bool,
    close_confirmation_open: bool,
    close_blocked_notice: bool,
    close_when_idle: bool,
    allow_close_once: bool,
}

impl FlasherApp {
    fn new(backend: Box<dyn FlashBackend>, mock_mode: bool, demo_image: Option<String>) -> Self {
        let mut state = GuiState::default();
        if let Some(path) = demo_image {
            state.select_mode(FlasherMode::DeveloperImage);
            state.select_developer_image(path);
        }
        let worker = BackendWorker::new(backend);
        let mut app = Self {
            state,
            worker,
            mock_mode,
            support_save_message: None,
            session_cleanup_pending: false,
            close_confirmation_open: false,
            close_blocked_notice: false,
            close_when_idle: false,
            allow_close_once: false,
        };
        if app.worker.refresh().is_err() {
            app.state.worker_unavailable();
        }
        app
    }

    fn poll_worker(&mut self) {
        while let Some(event) = self.worker.try_next_event() {
            match event {
                WorkerEvent::Devices(result) => {
                    if self.state.apply_devices(result) {
                        self.session_cleanup_pending = true;
                    }
                }
                WorkerEvent::Detected(result) => {
                    if !self.state.finish_detect(result) {
                        self.session_cleanup_pending = true;
                    }
                }
                WorkerEvent::Progress(update) => self.state.apply_progress(update),
                WorkerEvent::FlashFinished {
                    failed_stage,
                    result,
                } => self.state.finish_flash(failed_stage, result),
                WorkerEvent::SessionClosed(result) => {
                    if let Err(error) = result {
                        self.state.session_cleanup_failed(error);
                    }
                }
            }
        }
        if self.session_cleanup_pending && !self.worker.is_busy() {
            self.request_session_cleanup();
        }
    }

    fn operation_active(&self) -> bool {
        self.state.workflow_locked() || self.worker.is_busy()
    }

    fn request_session_cleanup(&mut self) {
        match self.worker.close_session(true) {
            Ok(()) => self.session_cleanup_pending = false,
            Err(WorkerRequestError::Busy) => self.session_cleanup_pending = true,
            Err(WorkerRequestError::Unavailable) => {
                self.session_cleanup_pending = false;
                self.state.worker_unavailable();
            }
        }
    }

    fn mode_tabs(&mut self, ui: &mut egui::Ui, operation_active: bool) {
        let mut mode = self.state.mode;
        ui.horizontal(|ui| {
            ui.add_enabled_ui(!operation_active, |ui| {
                ui.selectable_value(&mut mode, FlasherMode::VerifiedRelease, "Verified Release");
                ui.selectable_value(&mut mode, FlasherMode::DeveloperImage, "Developer Image");
            });
        });
        if mode != self.state.mode && self.state.select_mode(mode) {
            self.request_session_cleanup();
        }
        ui.separator();
    }

    fn verified_release(&mut self, ui: &mut egui::Ui) {
        ui.heading("Verified Release");
        ui.add_space(8.0);
        ui.label(
            "Verified Release mode is unavailable in this alpha because no production release \
             manifest, artifact, or trusted production public key has been published.",
        );
        ui.add_space(8.0);
        ui.colored_label(
            egui::Color32::LIGHT_GREEN,
            "Stable mode remains fail-closed: unsigned or untrusted firmware cannot be selected.",
        );
        ui.add_enabled(false, egui::Button::new("Download verified release"));
    }

    fn developer_image(&mut self, ui: &mut egui::Ui) {
        ui.heading("Developer Image");
        ui.colored_label(
            egui::Color32::YELLOW,
            "Unsigned local firmware is not a verified release. This mode performs a factory erase.",
        );
        ui.add_space(6.0);
        let operation_active = self.operation_active();

        match self.state.developer_gate {
            DeveloperGate::Disabled => {
                if ui
                    .add_enabled(
                        !operation_active,
                        egui::Button::new("Enable Developer Mode…"),
                    )
                    .clicked()
                {
                    self.state.begin_developer_enable();
                }
            }
            DeveloperGate::AwaitingConfirmation => {
                ui.group(|ui| {
                    ui.strong("Confirm Developer Mode");
                    ui.label(
                        "I understand that the selected local image is unsigned and cannot be \
                         represented as verified.",
                    );
                    ui.horizontal(|ui| {
                        if ui
                            .add_enabled(!operation_active, egui::Button::new("Cancel"))
                            .clicked()
                        {
                            self.state.confirm_developer_enable(false);
                        }
                        if ui
                            .add_enabled(
                                !operation_active,
                                egui::Button::new("Enable unsigned local images"),
                            )
                            .clicked()
                        {
                            self.state.confirm_developer_enable(true);
                        }
                    });
                });
            }
            DeveloperGate::Enabled => {
                ui.horizontal(|ui| {
                    ui.colored_label(egui::Color32::YELLOW, "DEVELOPER MODE ENABLED");
                    if ui
                        .add_enabled(!operation_active, egui::Button::new("Disable").small())
                        .clicked()
                    {
                        self.state.disable_developer_mode();
                    }
                });
                self.device_section(ui);
                self.image_section(ui);
                self.flash_section(ui);
            }
        }
    }

    fn device_section(&mut self, ui: &mut egui::Ui) {
        ui.separator();
        ui.strong("1. Serial device");
        let operation_active = self.operation_active();
        ui.horizontal(|ui| {
            let selected_text = self
                .state
                .selected_port
                .clone()
                .unwrap_or_else(|| "No serial device".to_owned());
            let previous_port = self.state.selected_port.clone();
            let mut selected_port = previous_port.clone();
            ui.add_enabled_ui(!operation_active, |ui| {
                egui::ComboBox::from_id_salt("serial-device")
                    .selected_text(selected_text)
                    .show_ui(ui, |ui| {
                        for device in &self.state.devices {
                            ui.selectable_value(
                                &mut selected_port,
                                Some(device.path.clone()),
                                &device.path,
                            );
                        }
                    });
            });
            if previous_port != selected_port && self.state.select_port(selected_port) {
                self.request_session_cleanup();
            }
            if ui
                .add_enabled(!operation_active, egui::Button::new("Refresh"))
                .clicked()
            {
                match self.worker.refresh() {
                    Ok(()) => {}
                    Err(WorkerRequestError::Busy) => self.state.worker_busy_rejected(),
                    Err(WorkerRequestError::Unavailable) => self.state.worker_unavailable(),
                }
            }
            if ui
                .add_enabled(!operation_active, egui::Button::new("Detect chip"))
                .clicked()
            {
                if let Some(request) = self.state.begin_detect() {
                    match self.worker.detect(request) {
                        Ok(()) => {}
                        Err(WorkerRequestError::Busy) => self.state.worker_busy_rejected(),
                        Err(WorkerRequestError::Unavailable) => self.state.worker_unavailable(),
                    }
                }
            }
        });
        if let Some(device) = self.state.selected_device() {
            let color = match device.permission {
                PermissionState::Accessible => egui::Color32::LIGHT_GREEN,
                PermissionState::PermissionDenied | PermissionState::Busy => {
                    egui::Color32::LIGHT_RED
                }
                PermissionState::Unavailable | PermissionState::Unknown => egui::Color32::YELLOW,
            };
            ui.colored_label(color, format!("Permission: {}", device.permission.as_str()));
            if let Some(usb) = &device.usb {
                ui.label(format!(
                    "USB {:04x}:{:04x}  {} {}",
                    usb.vendor_id,
                    usb.product_id,
                    usb.manufacturer.as_deref().unwrap_or("Unknown vendor"),
                    usb.product.as_deref().unwrap_or("Unknown product")
                ));
            }
        }
        if let Some(detected) = &self.state.detected {
            ui.label(format!(
                "Detected {} with {} MiB flash{}",
                detected.chip_family.as_str(),
                detected.flash_size / (1024 * 1024),
                detected
                    .revision
                    .as_deref()
                    .map_or(String::new(), |revision| format!(", revision {revision}"))
            ));
        }
        ui.label(format!("Profile: {}", self.state.profile.display_name));
        ui.small(&self.state.profile.manual_bootloader_guidance);
        if self
            .state
            .selected_device()
            .is_some_and(|device| device.permission == PermissionState::PermissionDenied)
        {
            ui.colored_label(
                egui::Color32::LIGHT_RED,
                "Do not run this GUI with sudo. Review the packaged udev/group instructions.",
            );
        }
    }

    fn image_section(&mut self, ui: &mut egui::Ui) {
        ui.separator();
        ui.strong("2. Local merged firmware image");
        ui.label("Enter a .bin path or drag a .bin file into this window.");
        let operation_active = self.operation_active();
        let mut image_path = self.state.image_path.clone();
        ui.horizontal(|ui| {
            if ui
                .add_enabled(
                    !operation_active,
                    egui::TextEdit::singleline(&mut image_path),
                )
                .changed()
            {
                self.state.update_image_path(image_path.clone());
            }
            if ui
                .add_enabled(!operation_active, egui::Button::new("Validate image"))
                .clicked()
            {
                let path = image_path.clone();
                self.state.select_developer_image(path);
            }
        });

        let dropped = ui.ctx().input(|input| input.raw.dropped_files.clone());
        if !operation_active {
            if let Some(path) = dropped.first().and_then(|file| file.path.as_deref()) {
                self.state.select_developer_image(path);
            }
        }
        if let (Some(size), Some(hash)) =
            (self.state.image_size, self.state.image_sha256.as_deref())
        {
            ui.label(format!("Size: {size} bytes"));
            ui.monospace(format!("SHA-256: {hash}"));
            if let Some(app_offset) = self.state.image_app_offset {
                ui.label(format!(
                    "Merged ESP32 structure: bootloader 0x1000, partitions 0x8000, app 0x{app_offset:x}"
                ));
            }
        }
    }

    fn flash_section(&mut self, ui: &mut egui::Ui) {
        ui.separator();
        ui.strong("3. Factory install");
        let operation_active = self.operation_active();
        let mut factory_confirmed = self.state.factory_confirmed;
        if ui
            .add_enabled(
                !operation_active,
                egui::Checkbox::new(
                    &mut factory_confirmed,
                    "I understand this factory install erases existing firmware and configuration.",
                ),
            )
            .changed()
        {
            self.state.set_factory_confirmed(factory_confirmed);
        }
        if ui
            .add_enabled(
                self.state.can_flash() && !operation_active,
                egui::Button::new("Erase, write, verify, and reset"),
            )
            .clicked()
        {
            if let Some(request) = self.state.begin_developer_flash() {
                match self.worker.flash(request) {
                    Ok(()) => {}
                    Err(WorkerRequestError::Busy) => self.state.worker_busy_rejected(),
                    Err(WorkerRequestError::Unavailable) => self.state.worker_unavailable(),
                }
            }
        }
    }

    fn status_panel(&mut self, ui: &mut egui::Ui) {
        ui.separator();
        ui.heading("Progress");
        let active = match &self.state.status {
            OperationStatus::Working { stage, .. } => Some(*stage),
            _ => None,
        };
        ui.horizontal_wrapped(|ui| {
            for stage in [
                FlashStage::Detect,
                FlashStage::Validate,
                FlashStage::ErasePolicy,
                FlashStage::Write,
                FlashStage::Verify,
                FlashStage::Reset,
            ] {
                let text = stage.label();
                if active == Some(stage) {
                    ui.strong(text);
                } else {
                    ui.label(text);
                }
                ui.label("→");
            }
            ui.label("Done");
        });
        match &self.state.status {
            OperationStatus::Idle => {
                ui.label("Ready.");
            }
            OperationStatus::Working { stage, fraction } => {
                ui.add(egui::ProgressBar::new(*fraction).text(format!("{}…", stage.label())));
                if *stage == FlashStage::Validate
                    && ui.button("Cancel before erase/write").clicked()
                {
                    self.worker.cancel_before_destructive();
                }
            }
            OperationStatus::Succeeded {
                bytes_written,
                image_sha256,
            } => {
                ui.colored_label(
                    egui::Color32::LIGHT_GREEN,
                    format!("{bytes_written} bytes written and device checksum verified."),
                );
                ui.label("Flashed image SHA-256:");
                ui.monospace(image_sha256);
            }
            OperationStatus::Failed(error) => {
                ui.colored_label(egui::Color32::LIGHT_RED, &error.summary);
                egui::CollapsingHeader::new("Technical details").show(ui, |ui| {
                    ui.monospace(&error.details);
                });
            }
        }
    }

    fn support_panel(&mut self, ui: &mut egui::Ui) {
        ui.separator();
        egui::CollapsingHeader::new("Redacted support report").show(ui, |ui| {
            let report = self.state.support_report(self.worker.backend_name());
            let json = report
                .to_pretty_json()
                .unwrap_or_else(|_| "{\"error\":\"report serialization failed\"}".to_owned());
            if ui.button("Copy report").clicked() {
                ui.ctx().copy_text(json.clone());
            }
            ui.horizontal(|ui| {
                ui.text_edit_singleline(&mut self.state.support_report_path);
                if ui.button("Save report").clicked() {
                    self.support_save_message = Some(
                        match fs::write(&self.state.support_report_path, json.as_bytes()) {
                            Ok(()) => {
                                format!("Saved {}", self.state.support_report_path)
                            }
                            Err(error) => format!("Could not save report: {error}"),
                        },
                    );
                }
            });
            if let Some(message) = &self.support_save_message {
                ui.label(message);
            }
        });
    }

    fn handle_close_request(&mut self, context: &egui::Context) {
        let close_requested = context.input(|input| input.viewport().close_requested());
        if close_requested && !self.allow_close_once {
            let disposition = self
                .state
                .close_disposition(self.worker.is_busy(), self.worker.is_destructive_active());
            if disposition != CloseDisposition::Allow {
                context.send_viewport_cmd(egui::ViewportCommand::CancelClose);
            }
            match disposition {
                CloseDisposition::Allow => {}
                CloseDisposition::ConfirmCancellation => {
                    self.close_confirmation_open = true;
                }
                CloseDisposition::WaitForDestructiveCompletion => {
                    self.close_blocked_notice = true;
                    self.close_when_idle = true;
                }
            }
        }

        if self.close_when_idle && !self.worker.is_busy() {
            self.allow_close_once = true;
            context.send_viewport_cmd(egui::ViewportCommand::Close);
        }
    }

    fn close_dialogs(&mut self, context: &egui::Context) {
        if self.close_confirmation_open {
            let mut keep_open = false;
            let mut cancel_and_close = false;
            egui::Window::new("Operation still active")
                .collapsible(false)
                .resizable(false)
                .show(context, |ui| {
                    ui.label(
                        "A detection, validation, or session-cleanup operation is still running. Chain Watcher must wait for the worker and close its device session before exiting.",
                    );
                    ui.horizontal(|ui| {
                        if ui.button("Keep flasher open").clicked() {
                            keep_open = true;
                        }
                        if ui.button("Finish safely, then close").clicked() {
                            cancel_and_close = true;
                        }
                    });
                });
            if keep_open {
                self.close_confirmation_open = false;
                self.close_when_idle = false;
            } else if cancel_and_close {
                self.worker.cancel_before_destructive();
                self.close_confirmation_open = false;
                self.close_when_idle = true;
            }
        }

        if self.close_blocked_notice {
            let mut keep_open = false;
            egui::Window::new("Flash operation cannot be interrupted")
                .collapsible(false)
                .resizable(false)
                .show(context, |ui| {
                    ui.colored_label(
                        egui::Color32::YELLOW,
                        "Erase, write, verification, or reset is in progress.",
                    );
                    ui.label(
                        "The window will stay open until the worker finishes and the device session is cleaned up. It will then close automatically.",
                    );
                    if ui.button("Keep flasher open when finished").clicked() {
                        keep_open = true;
                    }
                });
            if keep_open {
                self.close_blocked_notice = false;
                self.close_when_idle = false;
            }
        }
    }
}

impl eframe::App for FlasherApp {
    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        self.poll_worker();
        self.handle_close_request(ui.ctx());
        if matches!(self.state.status, OperationStatus::Working { .. }) || self.worker.is_busy() {
            ui.ctx()
                .request_repaint_after(std::time::Duration::from_millis(16));
        }
        egui::Panel::top("header").show(ui, |ui| {
            ui.horizontal(|ui| {
                ui.heading("Chain Watcher Flasher");
                ui.label(env!("CARGO_PKG_VERSION"));
                if self.mock_mode {
                    ui.colored_label(egui::Color32::LIGHT_BLUE, "MOCK / DEMO BACKEND");
                }
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    ui.label("Linux · no telemetry");
                });
            });
        });
        egui::CentralPanel::default().show(ui, |ui| {
            let operation_active = self.operation_active();
            self.mode_tabs(ui, operation_active);
            egui::ScrollArea::vertical().show(ui, |ui| {
                match self.state.mode {
                    FlasherMode::VerifiedRelease => self.verified_release(ui),
                    FlasherMode::DeveloperImage => self.developer_image(ui),
                }
                self.status_panel(ui);
                self.support_panel(ui);
            });
        });
        self.close_dialogs(ui.ctx());
    }
}
