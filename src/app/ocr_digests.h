#pragma once
// Pinned to scripts/release-inputs.sha256. The packager checks for drift.
namespace md::setup {
inline constexpr struct OcrDigest {const wchar_t* file;const wchar_t* hash;} ocrDigests[]{
    {L"ocr_gpu/DirectML.dll",L"9c9e6d822561c6c41b90e6994b3e8857cf1d66dbfb1e0c4c799c7c89b4e92da1"},
    {L"ocr_gpu/madodra_ocr_gpu.dll",L"2c6c4a9f9d80e30e2e4727ca54616ce31e717b673cf2e21e1f8a4ccc32fbeeac"},
    {L"ocr_gpu/models_5s/det.onnx",L"8d410a2437a08e0eff2435df99a66e3409f6b62a7a3c0cf35cc22d2b35775390"},
    {L"ocr_gpu/models_5s/dict.txt",L"3a737aff6dc4e3e0bbb6bf80a1f39cdaa64c8c22e518bdd13dd71b130f9191aa"},
    {L"ocr_gpu/models_5s/rec.onnx",L"6ca17f798dd78ee9b5aa56383cf21aa119c6dce656152793d788ee4f0c5e3361"},
    {L"ocr_gpu/models_v6_medium/det.onnx",L"54ba53e98bd40506c1af6a5fe89c54c08d7ba4cd869562078f1638e347e63621"},
    {L"ocr_gpu/models_v6_medium/dict.txt",L"3a737aff6dc4e3e0bbb6bf80a1f39cdaa64c8c22e518bdd13dd71b130f9191aa"},
    {L"ocr_gpu/models_v6_medium/rec.onnx",L"3b2f6821e850d0eb6ca15f5584ff6710d5babb6273fff9bfa367dc729c5b1360"},
    {L"ocr_gpu/models_v6_small/det.onnx",L"204328d0f65488272fb02b03d8b64d50b3783d57547b431f25b3672ea3de1ed3"},
    {L"ocr_gpu/models_v6_small/dict.txt",L"3a737aff6dc4e3e0bbb6bf80a1f39cdaa64c8c22e518bdd13dd71b130f9191aa"},
    {L"ocr_gpu/models_v6_small/rec.onnx",L"6ca17f798dd78ee9b5aa56383cf21aa119c6dce656152793d788ee4f0c5e3361"},
    {L"ocr_gpu/models/det.onnx",L"8d410a2437a08e0eff2435df99a66e3409f6b62a7a3c0cf35cc22d2b35775390"},
    {L"ocr_gpu/models/dict.txt",L"1604b33ecac10e9d677e5e5a09d835b4bb18c3ec9f3c185d4001f81ab29a06f0"},
    {L"ocr_gpu/models/rec.onnx",L"736486665b5f7f874ef7b879ffa148e2b65b7795cd32b2269758693a0daa61c0"},
    {L"ocr_gpu/onnxruntime_providers_shared.dll",L"265c8daf29637cb259cac8be9f08f2cd45f3883f0f0e4949cbfddd5b4cbec3b6"},
    {L"ocr_gpu/onnxruntime.dll",L"e7eedec6a6f26dc39dc948276a75ef6d2bee3fff944d874ceed0bbd3b97bff40"},
    {L"ocr_gpu/scene_cls.onnx",L"60576416cee6a93c1dfbe82a7127b9d26745ff7ffd1c3f4b3ecb744e5fba1ed0"},
    {L"ocr_gpu/scene_labels.txt",L"8250cc0681aef3d794c8dda48372cea8f4c6a4464200b4acd5e1ba5191d0f397"},
    {L"ocr_gpu/msvcp140.dll",L"0f885b509a685d2bbfa652fed26b5fb31d88fbdab0a978c641d1c7b8aa460aa9"},
    {L"ocr_gpu/msvcp140_1.dll",L"bfad5aef4c63a669e3c140655cdfdf395b6c979b400a447bd5dcb65ed8826c3d"},
    {L"ocr_gpu/vcruntime140.dll",L"d5e4d9a3e835fa679450145d6a7d94e36573a509317111904d9b3712c30d9066"},
    {L"ocr_gpu/vcruntime140_1.dll",L"1f2d41c4aa5db0bc33ebf7b66d72943a817d7ce6cbe880502a9403823633093f"},
};
}
