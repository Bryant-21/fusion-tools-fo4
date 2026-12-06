#pragma once

namespace RE {
    class PlayerCamera;
}

namespace fusiontools {
    // One CSV row per frame while the dialogue camera or menu is active, plus a second either side, written under
    // <F4SE log folder>/FusionTools/DialogueCamera. Columns: tools/dialogue_cam_trace.py; engine notes: src/re/dialogue_camera.md.
    class DialogueCameraTrace {
    public:
        // Arms the trace; call once at kGameDataReady when LogDialogueCamera is on.
        static void Install();
        // CameraUpdateHook, after PlayerCamera::UpdateCamera. Does nothing until Install.
        static void Sample(RE::PlayerCamera& a_camera);
    };
}
