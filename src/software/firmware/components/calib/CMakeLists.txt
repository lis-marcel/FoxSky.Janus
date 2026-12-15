# Obie zależności prywatne: calib.h nie używa typów lock_ctrl ani NVS.
idf_component_register(SRCS "calib.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES lock_ctrl nvs_flash)
