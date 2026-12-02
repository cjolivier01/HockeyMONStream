{
  global:
    extern "C++" {
      hm::gpu::SetVaImportMode*;
      hm::gpu::VaImportCountsNow*;
      hm::gpu::VaHipFrame::*;
      hm::gpu::va_import_testing::Set*Hook*;
    };
  local: *;
};
