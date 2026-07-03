idf_component_register(SRC_DIRS          "."
                       PRIV_INCLUDE_DIRS ".")

# esp-matter benoetigt CHIP_HAVE_CONFIG_H fuer alle Quellen, die CHIP-Header ziehen.
target_compile_options(${COMPONENT_LIB} PRIVATE "-DCHIP_HAVE_CONFIG_H")
