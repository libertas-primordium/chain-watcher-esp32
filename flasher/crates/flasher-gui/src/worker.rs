use std::{
    sync::{
        atomic::{AtomicBool, AtomicUsize, Ordering},
        mpsc::{self, Receiver, Sender},
        Arc, Mutex,
    },
    thread::{self, JoinHandle},
};

use chain_watcher_flasher_backend::{
    DetectRequest, DetectedChip, FlashBackend, FlashError, FlashRequest, FlashResult, FlashStage,
    ProgressSink, ProgressUpdate, ResetRequest, SerialDevice,
};

enum WorkerCommand {
    Refresh,
    Detect(DetectRequest),
    Flash {
        request: Box<FlashRequest>,
        cancelled: Arc<AtomicBool>,
    },
    CloseSession {
        reset_device: bool,
    },
    Shutdown,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WorkerRequestError {
    Busy,
    Unavailable,
}

#[derive(Debug)]
pub enum WorkerEvent {
    Devices(Result<Vec<SerialDevice>, FlashError>),
    Detected(Result<DetectedChip, FlashError>),
    Progress(ProgressUpdate),
    FlashFinished {
        failed_stage: FlashStage,
        result: Result<FlashResult, FlashError>,
    },
    SessionClosed(Result<(), FlashError>),
}

pub struct BackendWorker {
    backend_name: &'static str,
    commands: Sender<WorkerCommand>,
    events: Receiver<WorkerEvent>,
    pending_commands: Arc<AtomicUsize>,
    active_cancellation: Arc<Mutex<Option<Arc<AtomicBool>>>>,
    destructive_active: Arc<AtomicBool>,
    handle: Option<JoinHandle<()>>,
}

impl BackendWorker {
    pub fn new(mut backend: Box<dyn FlashBackend>) -> Self {
        let backend_name = backend.backend_name();
        let (command_tx, command_rx) = mpsc::channel();
        let (event_tx, event_rx) = mpsc::channel();
        let pending_commands = Arc::new(AtomicUsize::new(0));
        let worker_pending_commands = Arc::clone(&pending_commands);
        let active_cancellation = Arc::new(Mutex::new(None));
        let worker_active_cancellation = Arc::clone(&active_cancellation);
        let destructive_active = Arc::new(AtomicBool::new(false));
        let worker_destructive_active = Arc::clone(&destructive_active);
        let handle = thread::Builder::new()
            .name("chain-watcher-flash-worker".to_owned())
            .spawn(move || {
                while let Ok(command) = command_rx.recv() {
                    match command {
                        WorkerCommand::Refresh => {
                            let _ = event_tx.send(WorkerEvent::Devices(backend.enumerate()));
                        }
                        WorkerCommand::Detect(request) => {
                            let _ = event_tx.send(WorkerEvent::Detected(backend.detect(request)));
                        }
                        WorkerCommand::Flash { request, cancelled } => {
                            let expected_size = request.expected_size;
                            let expected_sha256 = request.expected_sha256.clone();
                            let reset = ResetRequest {
                                port_path: request.port_path.clone(),
                            };
                            let (result, failed_stage) = {
                                let mut progress = ChannelProgress {
                                    events: &event_tx,
                                    cancelled: &cancelled,
                                    destructive_active: &worker_destructive_active,
                                    last_stage: FlashStage::Validate,
                                };
                                let result = backend.flash(*request, &mut progress);
                                (result, progress.last_stage)
                            };
                            let (result, failed_stage) = match result {
                                Ok(result) => {
                                    let result = match validate_backend_result(
                                        result,
                                        expected_size,
                                        &expected_sha256,
                                    ) {
                                        Ok(result) => result,
                                        Err(error) => {
                                            let _ = backend.close_session(true);
                                            let _ = event_tx.send(WorkerEvent::FlashFinished {
                                                failed_stage: FlashStage::Verify,
                                                result: Err(error),
                                            });
                                            worker_destructive_active
                                                .store(false, Ordering::Release);
                                            *worker_active_cancellation.lock().unwrap_or_else(
                                                std::sync::PoisonError::into_inner,
                                            ) = None;
                                            worker_pending_commands.fetch_sub(1, Ordering::AcqRel);
                                            continue;
                                        }
                                    };
                                    worker_destructive_active.store(true, Ordering::Release);
                                    let _ = event_tx.send(WorkerEvent::Progress(ProgressUpdate {
                                        stage: FlashStage::Reset,
                                        fraction: 0.0,
                                    }));
                                    match backend.reset(reset) {
                                        Ok(()) => {
                                            let _ = event_tx.send(WorkerEvent::Progress(
                                                ProgressUpdate {
                                                    stage: FlashStage::Reset,
                                                    fraction: 1.0,
                                                },
                                            ));
                                            (Ok(result), FlashStage::Complete)
                                        }
                                        Err(error) => {
                                            let _ = backend.close_session(true);
                                            (Err(error), FlashStage::Reset)
                                        }
                                    }
                                }
                                Err(error) => {
                                    let _ = backend.close_session(true);
                                    (Err(error), failed_stage)
                                }
                            };
                            let _ = event_tx.send(WorkerEvent::FlashFinished {
                                failed_stage,
                                result,
                            });
                            worker_destructive_active.store(false, Ordering::Release);
                            *worker_active_cancellation
                                .lock()
                                .unwrap_or_else(std::sync::PoisonError::into_inner) = None;
                        }
                        WorkerCommand::CloseSession { reset_device } => {
                            let result = backend.close_session(reset_device);
                            let _ = event_tx.send(WorkerEvent::SessionClosed(result));
                        }
                        WorkerCommand::Shutdown => {
                            let _ = backend.close_session(true);
                            break;
                        }
                    }
                    worker_pending_commands.fetch_sub(1, Ordering::AcqRel);
                }
            })
            .expect("failed to start flasher worker thread");
        Self {
            backend_name,
            commands: command_tx,
            events: event_rx,
            pending_commands,
            active_cancellation,
            destructive_active,
            handle: Some(handle),
        }
    }

    pub const fn backend_name(&self) -> &'static str {
        self.backend_name
    }

    pub fn refresh(&self) -> Result<(), WorkerRequestError> {
        self.send_exclusive(WorkerCommand::Refresh)
    }

    pub fn detect(&self, request: DetectRequest) -> Result<(), WorkerRequestError> {
        self.send_exclusive(WorkerCommand::Detect(request))
    }

    pub fn flash(&self, request: FlashRequest) -> Result<(), WorkerRequestError> {
        self.reserve()?;
        let cancelled = Arc::new(AtomicBool::new(false));
        *self
            .active_cancellation
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner) = Some(Arc::clone(&cancelled));
        if self
            .commands
            .send(WorkerCommand::Flash {
                request: Box::new(request),
                cancelled,
            })
            .is_err()
        {
            *self
                .active_cancellation
                .lock()
                .unwrap_or_else(std::sync::PoisonError::into_inner) = None;
            self.pending_commands.fetch_sub(1, Ordering::AcqRel);
            return Err(WorkerRequestError::Unavailable);
        }
        Ok(())
    }

    /// `espflash` cannot safely interrupt after erase/write begins. The
    /// backend observes this flag at the final pre-destructive boundary.
    pub fn cancel_before_destructive(&self) -> bool {
        let cancellation = self
            .active_cancellation
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner)
            .clone();
        if let Some(cancellation) = cancellation {
            cancellation.store(true, Ordering::Release);
            true
        } else {
            false
        }
    }

    pub fn close_session(&self, reset_device: bool) -> Result<(), WorkerRequestError> {
        self.send_exclusive(WorkerCommand::CloseSession { reset_device })
    }

    pub fn is_busy(&self) -> bool {
        self.pending_commands.load(Ordering::Acquire) != 0
    }

    pub fn is_destructive_active(&self) -> bool {
        self.destructive_active.load(Ordering::Acquire)
    }

    pub fn try_next_event(&self) -> Option<WorkerEvent> {
        self.events.try_recv().ok()
    }

    fn reserve(&self) -> Result<(), WorkerRequestError> {
        self.pending_commands
            .compare_exchange(0, 1, Ordering::AcqRel, Ordering::Acquire)
            .map(|_| ())
            .map_err(|_| WorkerRequestError::Busy)
    }

    fn send_exclusive(&self, command: WorkerCommand) -> Result<(), WorkerRequestError> {
        self.reserve()?;
        if self.commands.send(command).is_err() {
            self.pending_commands.fetch_sub(1, Ordering::AcqRel);
            return Err(WorkerRequestError::Unavailable);
        }
        Ok(())
    }
}

fn validate_backend_result(
    result: FlashResult,
    expected_size: u64,
    expected_sha256: &str,
) -> Result<FlashResult, FlashError> {
    if !result.verified {
        return Err(FlashError::Verify(
            "backend did not report a verified device write".to_owned(),
        ));
    }
    if result.bytes_written != expected_size {
        return Err(FlashError::Verify(
            "backend byte count does not match the immutable image".to_owned(),
        ));
    }
    if result.image_sha256 != expected_sha256 {
        return Err(FlashError::Verify(
            "backend image digest does not match the immutable image".to_owned(),
        ));
    }
    Ok(result)
}

impl Drop for BackendWorker {
    fn drop(&mut self) {
        self.cancel_before_destructive();
        let _ = self.commands.send(WorkerCommand::Shutdown);
        if let Some(handle) = self.handle.take() {
            let _ = handle.join();
        }
    }
}

struct ChannelProgress<'a> {
    events: &'a Sender<WorkerEvent>,
    cancelled: &'a AtomicBool,
    destructive_active: &'a AtomicBool,
    last_stage: FlashStage,
}

impl ProgressSink for ChannelProgress<'_> {
    fn on_progress(&mut self, update: ProgressUpdate) {
        self.last_stage = update.stage;
        if matches!(
            update.stage,
            FlashStage::ErasePolicy | FlashStage::Write | FlashStage::Verify | FlashStage::Reset
        ) {
            self.destructive_active.store(true, Ordering::Release);
        }
        let _ = self.events.send(WorkerEvent::Progress(update));
    }

    fn is_cancelled(&self) -> bool {
        self.cancelled.load(Ordering::Acquire)
    }
}

#[cfg(test)]
mod tests {
    use std::{
        sync::{mpsc, Arc, Mutex},
        time::{Duration, Instant},
    };

    use chain_watcher_flasher_backend::{
        generic_esp32dev_headless_profile, DetectedChip, FlashResult, InstallMode,
        MockFlashBackend, PermissionState,
    };
    use chain_watcher_flasher_core::{ChipFamily, LoadedArtifact, MAX_FIRMWARE_ARTIFACT_BYTES};
    use md5::{Digest as _, Md5};
    use sha2::Sha256;

    use super::*;

    fn synthetic_factory_image() -> LoadedArtifact {
        const BOOTLOADER_OFFSET: usize = 0x1000;
        const TABLE_OFFSET: usize = 0x8000;
        const APP_OFFSET: usize = 0x10000;
        const HEADER_LEN: usize = 24;
        const MD5_PREFIX: [u8; 16] = [
            0xeb, 0xeb, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
            0xff, 0xff,
        ];
        let mut image = vec![0xff; APP_OFFSET + 128];
        for offset in [BOOTLOADER_OFFSET, APP_OFFSET] {
            image[offset..offset + HEADER_LEN].fill(0);
            image[offset] = 0xe9;
            image[offset + 1] = 1;
            image[offset + 2] = 2;
            image[offset + 3] = 0x20;
            image[offset + 23] = 1;
            let segment = offset + HEADER_LEN;
            image[segment..segment + 4].copy_from_slice(&0x3f40_0020_u32.to_le_bytes());
            image[segment + 4..segment + 8].copy_from_slice(&4_u32.to_le_bytes());
            image[segment + 8..segment + 12].copy_from_slice(&[1, 2, 3, 4]);
            image[segment + 12..offset + 47].fill(0);
            image[offset + 47] = 0xef ^ 1 ^ 2 ^ 3 ^ 4;
            let digest = Sha256::digest(&image[offset..offset + 48]);
            image[offset + 48..offset + 80].copy_from_slice(&digest);
        }
        let partitions: [(u8, u8, u32, u32, &[u8]); 5] = [
            (1, 2, 0x9000, 0x5000, b"nvs"),
            (1, 0, 0xe000, 0x2000, b"otadata"),
            (0, 0x10, APP_OFFSET as u32, 0x1f0000, b"app0"),
            (0, 0x11, 0x200000, 0x1f0000, b"app1"),
            (1, 2, 0x3f0000, 0x10000, b"appdata"),
        ];
        for (index, (partition_type, subtype, offset, size, label)) in
            partitions.into_iter().enumerate()
        {
            let start = TABLE_OFFSET + index * 32;
            let entry = &mut image[start..start + 32];
            entry.fill(0);
            entry[0..2].copy_from_slice(&0x50aa_u16.to_le_bytes());
            entry[2] = partition_type;
            entry[3] = subtype;
            entry[4..8].copy_from_slice(&offset.to_le_bytes());
            entry[8..12].copy_from_slice(&size.to_le_bytes());
            entry[12..12 + label.len()].copy_from_slice(label);
        }
        let entries_end = TABLE_OFFSET + 5 * 32;
        let digest = Md5::digest(&image[TABLE_OFFSET..entries_end]);
        let md5_entry = &mut image[entries_end..entries_end + 32];
        md5_entry[..16].copy_from_slice(&MD5_PREFIX);
        md5_entry[16..].copy_from_slice(&digest);
        image.truncate(APP_OFFSET + 80);
        LoadedArtifact::from_bytes(image, MAX_FIRMWARE_ARTIFACT_BYTES).unwrap()
    }

    fn request() -> FlashRequest {
        let image = synthetic_factory_image();
        let digest = image.digest().clone();
        let profile = generic_esp32dev_headless_profile();
        FlashRequest {
            port_path: "/dev/ttyCHAINWATCHER0".to_owned(),
            detected: DetectedChip {
                port_path: "/dev/ttyCHAINWATCHER0".to_owned(),
                chip_family: ChipFamily::Esp32,
                flash_size: profile.minimum_flash_size,
                revision: None,
            },
            profile,
            image,
            expected_size: digest.size,
            expected_sha256: digest.sha256,
            offset: 0,
            install_mode: InstallMode::FactoryInstall,
            developer_image: true,
            destructive_confirmation: true,
        }
    }

    #[test]
    fn worker_streams_flash_stages_and_performs_reset() {
        let worker = BackendWorker::new(Box::new(MockFlashBackend::default()));
        worker.flash(request()).unwrap();
        let deadline = Instant::now() + Duration::from_secs(2);
        let mut stages = Vec::new();
        let result = loop {
            assert!(Instant::now() < deadline, "worker timed out");
            if let Some(event) = worker.try_next_event() {
                match event {
                    WorkerEvent::Progress(update) => stages.push(update.stage),
                    WorkerEvent::FlashFinished { result, .. } => break result,
                    WorkerEvent::Devices(_)
                    | WorkerEvent::Detected(_)
                    | WorkerEvent::SessionClosed(_) => {}
                }
            } else {
                thread::yield_now();
            }
        };
        assert!(matches!(result, Ok(FlashResult { verified: true, .. })));
        for expected in [
            FlashStage::Validate,
            FlashStage::ErasePolicy,
            FlashStage::Write,
            FlashStage::Verify,
            FlashStage::Reset,
        ] {
            assert!(stages.contains(&expected));
        }
    }

    #[test]
    fn worker_rejects_unverified_backend_success_and_cleans_session() {
        let close_count = Arc::new(Mutex::new(0_u32));
        let worker = BackendWorker::new(Box::new(UnverifiedBackend {
            close_count: Arc::clone(&close_count),
        }));
        worker.flash(request()).unwrap();
        let deadline = Instant::now() + Duration::from_secs(1);
        loop {
            assert!(Instant::now() < deadline, "worker result timed out");
            if let Some(WorkerEvent::FlashFinished {
                failed_stage,
                result,
            }) = worker.try_next_event()
            {
                assert_eq!(failed_stage, FlashStage::Verify);
                assert!(matches!(result, Err(FlashError::Verify(_))));
                break;
            }
            thread::yield_now();
        }
        let deadline = Instant::now() + Duration::from_secs(1);
        while worker.is_busy() {
            assert!(Instant::now() < deadline, "worker cleanup timed out");
            thread::yield_now();
        }
        assert_eq!(*close_count.lock().unwrap(), 1);
    }

    #[test]
    fn detect_runs_on_worker_instead_of_caller_thread() {
        let (entered_tx, entered_rx) = mpsc::channel();
        let (release_tx, release_rx) = mpsc::channel();
        let worker = BackendWorker::new(Box::new(BlockingDetectBackend {
            entered: entered_tx,
            release: release_rx,
        }));
        worker
            .detect(DetectRequest {
                port_path: "/dev/ttySYNTHETIC".to_owned(),
            })
            .unwrap();
        entered_rx.recv_timeout(Duration::from_secs(1)).unwrap();

        // The caller remains live while detection is blocked in the worker.
        assert!(worker.try_next_event().is_none());
        release_tx.send(()).unwrap();
        let deadline = Instant::now() + Duration::from_secs(1);
        loop {
            assert!(Instant::now() < deadline, "detect result timed out");
            if matches!(worker.try_next_event(), Some(WorkerEvent::Detected(Ok(_)))) {
                break;
            }
            thread::yield_now();
        }
    }

    #[test]
    fn cancellation_crosses_channel_before_destructive_boundary() {
        let (at_boundary_tx, at_boundary_rx) = mpsc::channel();
        let (continue_tx, continue_rx) = mpsc::channel();
        let cleanup_count = Arc::new(Mutex::new(0_u32));
        let worker = BackendWorker::new(Box::new(CancellableBackend {
            at_boundary: at_boundary_tx,
            continue_from_boundary: continue_rx,
            cleanup_count: Arc::clone(&cleanup_count),
        }));
        worker.flash(request()).unwrap();
        at_boundary_rx.recv_timeout(Duration::from_secs(1)).unwrap();
        assert_eq!(worker.flash(request()), Err(WorkerRequestError::Busy));
        assert!(worker.cancel_before_destructive());
        continue_tx.send(()).unwrap();

        let deadline = Instant::now() + Duration::from_secs(1);
        loop {
            assert!(Instant::now() < deadline, "cancel result timed out");
            if let Some(WorkerEvent::FlashFinished {
                failed_stage,
                result,
            }) = worker.try_next_event()
            {
                assert_eq!(failed_stage, FlashStage::Validate);
                assert!(matches!(
                    result,
                    Err(FlashError::CancelledBeforeDestructive)
                ));
                break;
            }
            thread::yield_now();
        }
        let deadline = Instant::now() + Duration::from_secs(1);
        while worker.is_busy() {
            assert!(Instant::now() < deadline, "worker cleanup timed out");
            thread::yield_now();
        }
        assert_eq!(*cleanup_count.lock().unwrap(), 1);
    }

    #[test]
    fn dropping_worker_waits_for_destructive_operation_and_joins_thread() {
        let (destructive_tx, destructive_rx) = mpsc::channel();
        let (release_tx, release_rx) = mpsc::channel();
        let reset_count = Arc::new(Mutex::new(0_u32));
        let close_count = Arc::new(Mutex::new(0_u32));
        let worker = BackendWorker::new(Box::new(BlockingDestructiveBackend {
            destructive: destructive_tx,
            release: release_rx,
            reset_count: Arc::clone(&reset_count),
            close_count: Arc::clone(&close_count),
        }));
        worker.flash(request()).unwrap();
        destructive_rx.recv_timeout(Duration::from_secs(1)).unwrap();
        assert!(worker.is_destructive_active());

        let (dropped_tx, dropped_rx) = mpsc::channel();
        let drop_thread = thread::spawn(move || {
            drop(worker);
            dropped_tx.send(()).unwrap();
        });
        assert!(matches!(
            dropped_rx.recv_timeout(Duration::from_millis(50)),
            Err(mpsc::RecvTimeoutError::Timeout)
        ));

        release_tx.send(()).unwrap();
        dropped_rx.recv_timeout(Duration::from_secs(1)).unwrap();
        drop_thread.join().unwrap();
        assert_eq!(*reset_count.lock().unwrap(), 1);
        assert_eq!(*close_count.lock().unwrap(), 1);
    }

    struct BlockingDetectBackend {
        entered: Sender<()>,
        release: Receiver<()>,
    }

    struct CancellableBackend {
        at_boundary: Sender<()>,
        continue_from_boundary: Receiver<()>,
        cleanup_count: Arc<Mutex<u32>>,
    }

    struct BlockingDestructiveBackend {
        destructive: Sender<()>,
        release: Receiver<()>,
        reset_count: Arc<Mutex<u32>>,
        close_count: Arc<Mutex<u32>>,
    }

    struct UnverifiedBackend {
        close_count: Arc<Mutex<u32>>,
    }

    impl FlashBackend for UnverifiedBackend {
        fn backend_name(&self) -> &'static str {
            "unverified-test"
        }

        fn enumerate(&self) -> Result<Vec<SerialDevice>, FlashError> {
            Ok(Vec::new())
        }

        fn detect(&mut self, _request: DetectRequest) -> Result<DetectedChip, FlashError> {
            unreachable!()
        }

        fn flash(
            &mut self,
            request: FlashRequest,
            progress: &mut dyn ProgressSink,
        ) -> Result<FlashResult, FlashError> {
            progress.on_progress(ProgressUpdate {
                stage: FlashStage::Verify,
                fraction: 1.0,
            });
            Ok(FlashResult {
                bytes_written: request.expected_size,
                verified: false,
                image_sha256: request.expected_sha256,
            })
        }

        fn reset(&mut self, _request: ResetRequest) -> Result<(), FlashError> {
            panic!("unverified result must not reach reset")
        }

        fn close_session(&mut self, _reset_device: bool) -> Result<(), FlashError> {
            *self.close_count.lock().unwrap() += 1;
            Ok(())
        }
    }

    impl FlashBackend for BlockingDestructiveBackend {
        fn backend_name(&self) -> &'static str {
            "blocking-destructive-test"
        }

        fn enumerate(&self) -> Result<Vec<SerialDevice>, FlashError> {
            Ok(Vec::new())
        }

        fn detect(&mut self, _request: DetectRequest) -> Result<DetectedChip, FlashError> {
            unreachable!()
        }

        fn flash(
            &mut self,
            request: FlashRequest,
            progress: &mut dyn ProgressSink,
        ) -> Result<FlashResult, FlashError> {
            progress.on_progress(ProgressUpdate {
                stage: FlashStage::ErasePolicy,
                fraction: 0.0,
            });
            self.destructive.send(()).unwrap();
            self.release.recv().unwrap();
            Ok(FlashResult {
                bytes_written: request.expected_size,
                verified: true,
                image_sha256: request.expected_sha256,
            })
        }

        fn reset(&mut self, _request: ResetRequest) -> Result<(), FlashError> {
            *self.reset_count.lock().unwrap() += 1;
            Ok(())
        }

        fn close_session(&mut self, _reset_device: bool) -> Result<(), FlashError> {
            *self.close_count.lock().unwrap() += 1;
            Ok(())
        }
    }

    impl FlashBackend for CancellableBackend {
        fn backend_name(&self) -> &'static str {
            "cancellable-test"
        }

        fn enumerate(&self) -> Result<Vec<SerialDevice>, FlashError> {
            Ok(Vec::new())
        }

        fn detect(&mut self, _request: DetectRequest) -> Result<DetectedChip, FlashError> {
            unreachable!()
        }

        fn flash(
            &mut self,
            _request: FlashRequest,
            progress: &mut dyn ProgressSink,
        ) -> Result<FlashResult, FlashError> {
            progress.on_progress(ProgressUpdate {
                stage: FlashStage::Validate,
                fraction: 1.0,
            });
            self.at_boundary.send(()).unwrap();
            self.continue_from_boundary.recv().unwrap();
            if progress.is_cancelled() {
                return Err(FlashError::CancelledBeforeDestructive);
            }
            unreachable!("test must cancel before destructive work")
        }

        fn reset(&mut self, _request: ResetRequest) -> Result<(), FlashError> {
            unreachable!()
        }

        fn close_session(&mut self, _reset_device: bool) -> Result<(), FlashError> {
            *self.cleanup_count.lock().unwrap() += 1;
            Ok(())
        }
    }

    impl FlashBackend for BlockingDetectBackend {
        fn backend_name(&self) -> &'static str {
            "blocking-test"
        }

        fn enumerate(&self) -> Result<Vec<SerialDevice>, FlashError> {
            Ok(vec![SerialDevice {
                path: "/dev/ttySYNTHETIC".to_owned(),
                usb: None,
                permission: PermissionState::Accessible,
            }])
        }

        fn detect(&mut self, request: DetectRequest) -> Result<DetectedChip, FlashError> {
            self.entered.send(()).unwrap();
            self.release.recv().unwrap();
            Ok(DetectedChip {
                port_path: request.port_path,
                chip_family: ChipFamily::Esp32,
                flash_size: 4 * 1024 * 1024,
                revision: None,
            })
        }

        fn flash(
            &mut self,
            _request: FlashRequest,
            _progress: &mut dyn ProgressSink,
        ) -> Result<FlashResult, FlashError> {
            unreachable!()
        }

        fn reset(&mut self, _request: ResetRequest) -> Result<(), FlashError> {
            unreachable!()
        }
    }
}
