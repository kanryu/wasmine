const char *wasmine_rsp_target_description(void)
{
    return "<?xml version=\"1.0\"?><target><architecture>wasm32</architecture>"
           "<feature name=\"org.gnu.gdb.wasm\">"
           "<reg name=\"pc\" regnum=\"0\" bitsize=\"64\" type=\"int64\" generic=\"pc\"/>"
           "<reg name=\"pc_function\" regnum=\"1\" bitsize=\"32\" type=\"int32\"/>"
           "<reg name=\"pc_offset\" regnum=\"2\" bitsize=\"32\" type=\"int32\"/>"
           "</feature></target>";
}
