# ADR-0007: no object may have read the platform/cxx HostPlatformViewProps.h that src/platform shadows.
execute_process(COMMAND ${RNL_NINJA} -C ${RNL_BUILD} -t deps OUTPUT_VARIABLE dependencies COMMAND_ERROR_IS_FATAL ANY)

if(NOT dependencies MATCHES "src/platform/react/renderer/components/view/HostPlatformViewProps.h")
    message(FATAL_ERROR "No object in ${RNL_BUILD} read the Linux HostPlatformViewProps.h")
endif()

if(dependencies MATCHES "platform/cxx/react/renderer/components/view/HostPlatformViewProps.h")
    message(FATAL_ERROR "An object was compiled against the platform/cxx HostPlatformViewProps.h")
endif()
