# RenderDoc ships no import library. Its replay API is reached through the
# three C entry points below; all other calls go through the returned
# ICaptureFile / IReplayController interfaces (virtual, no link-time symbols).
# Generate a .def so lib.exe can produce the import library at build time.
set(names
    RENDERDOC_GetAPI
    RENDERDOC_InitialiseReplay
    RENDERDOC_ShutdownReplay
    RENDERDOC_OpenCaptureFile
    RENDERDOC_FreeArrayMem
    RENDERDOC_AllocArrayMem
    RENDERDOC_ResourceFormatName
    RENDERDOC_LogMessage)
set(lines "LIBRARY renderdoc.dll" "EXPORTS")
foreach(n ${names})
    list(APPEND lines "    ${n}")
endforeach()
string(REPLACE ";" "\n" text "${lines}")
file(WRITE "${OUT}" "${text}\n")
