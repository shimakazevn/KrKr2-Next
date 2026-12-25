import QuartzCore

/// The engine. All calls belong to the main thread; the frames run there too.
final class Engine {
    enum State { case starting, running, failed }

    private var handle: engine_handle_t?

    var lastError: String { engine_get_last_error(handle).map { String(cString: $0) } ?? "" }

    /// Starts opening the game in the background; false when that is impossible.
    func open(_ game: Game, width: UInt32, height: UInt32) -> Bool {
        for (name, slice) in game.archives {
            // An archive that really lies in the folder replaces the one of the data file.
            let path = game.folder.appendingPathComponent(name).path
            engine_add_embedded_file(path, slice.file.path, slice.offset, slice.size)
        }
        let kept = Patches.mount()
        let cache = kept.isEmpty ? FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0].path : kept
        let created = game.folder.path.withCString { writable in
            cache.withCString { cache in
                var desc = engine_create_desc_t()
                desc.struct_size = UInt32(MemoryLayout<engine_create_desc_t>.stride)
                desc.api_version = 0x01000000
                desc.writable_path_utf8 = writable
                desc.cache_path_utf8 = cache
                return engine_create(&desc, &handle)
            }
        }
        guard created == ENGINE_RESULT_OK else { return false }
        set(ENGINE_OPTION_RENDERER, ENGINE_RENDERER_OPENGL)
        set(ENGINE_OPTION_MEMORY_PROFILE, ENGINE_MEMORY_PROFILE_AGGRESSIVE)
        set(ENGINE_OPTION_MEMORY_BUDGET_MB, "0")
        set(ENGINE_OPTION_MEMORY_LOG_INTERVAL_MS, "12000")
        set(ENGINE_OPTION_PSB_CACHE_MB, "128")
        set(ENGINE_OPTION_PSB_CACHE_ENTRIES, "1024")
        set(ENGINE_OPTION_ARCHIVE_CACHE_COUNT, "20")
        set(ENGINE_OPTION_AUTOPATH_CACHE_COUNT, "192")
        resize(width: width, height: height)
        engine_set_confirm_close(1)
        return engine_open_game_async(handle, game.folder.appendingPathComponent("data.xp3").path, nil) == ENGINE_RESULT_OK
    }

    private func set(_ key: String, _ value: String) {
        key.withCString { key in
            value.withCString { value in
                var option = engine_option_t()
                option.key_utf8 = key
                option.value_utf8 = value
                _ = engine_set_option(handle, &option)
            }
        }
    }

    var state: State {
        var state: UInt32 = 0
        engine_get_startup_state(handle, &state)
        switch state {
        case ENGINE_STARTUP_STATE_SUCCEEDED.rawValue: return .running
        case ENGINE_STARTUP_STATE_FAILED.rawValue: return .failed
        default: return .starting
        }
    }

    /// Lets the engine draw straight into the layer.
    func attach(_ layer: CALayer, width: UInt32, height: UInt32) -> Bool {
        engine_set_render_target_surface(handle, Unmanaged.passUnretained(layer).toOpaque(), width, height) == ENGINE_RESULT_OK
    }

    func resize(width: UInt32, height: UInt32) {
        engine_set_surface_size(handle, width, height)
    }

    func tick(milliseconds: UInt32) -> Bool {
        engine_tick(handle, milliseconds) == ENGINE_RESULT_OK
    }

    /// Whether the game wants to close since the last call; it goes on until confirmClose().
    func takeCloseRequest() -> Bool {
        var asked: UInt32 = 0
        return engine_take_close_request(&asked) == ENGINE_RESULT_OK && asked != 0
    }
    func confirmClose() { engine_confirm_close() }
    /// The button for it was pressed, once.
    func takeGamepadMenu() -> Bool {
        var asked: UInt32 = 0
        return engine_take_gamepad_menu(&asked) == ENGINE_RESULT_OK && asked != 0
    }
    /// A picture that the game just saved, once.
    func takeSavedPicture() -> URL? {
        var path = [CChar](repeating: 0, count: 4096)
        guard engine_take_saved_picture(&path, path.count) == ENGINE_RESULT_OK, path[0] != 0 else { return nil }
        return URL(fileURLWithPath: String(cString: path))
    }

    func pause() { engine_pause(handle) }
    func resume() { engine_resume(handle) }

    func touch(_ type: engine_input_event_type_t, pointer: Int32, x: Double, y: Double, dx: Double, dy: Double, time: Double) {
        var event = engine_input_event_t()
        event.struct_size = UInt32(MemoryLayout<engine_input_event_t>.stride)
        event.type = type.rawValue
        event.timestamp_micros = UInt64(time * 1_000_000)
        event.x = x
        event.y = y
        event.delta_x = dx
        event.delta_y = dy
        event.pointer_id = pointer
        engine_send_input(handle, &event)
    }
}
