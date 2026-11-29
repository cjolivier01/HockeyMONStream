/* What libhstream_dsbase exports: the SDK's families of names, which are what
 * plugins call, and this library's own. Everything else stays inside it: the
 * pinned sources have helpers with plain names, such as copy_user_meta and
 * increase_pool_size, that would otherwise enter every process that loads it. */
{
  global:
    nvds_*;
    gst_nv*;
    gst_buffer_add_nvds_meta;
    gst_buffer_get_nvds_meta;
    gst_buffer_get_nvds_batch_meta;
    gst_compute_hw_get_type;
    gst_video_interpolation_method_get_type;
    NvBufSurface*;
    NvBufSurfTransform*;
    hm_dsbase_*;
  local:
    *;
};
