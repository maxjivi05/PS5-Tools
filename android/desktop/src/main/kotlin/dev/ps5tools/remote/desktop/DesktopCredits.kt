package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.R
import dev.ps5tools.remote.ui.Credit

object DesktopCredits {
    val all: List<Credit> = listOfNotNull(
        Credit(R.string.credit_androidx_compose, R.string.author_android, R.string.lic_apache),
        Credit(R.string.credit_androidx_lifecycle, R.string.author_android, R.string.lic_apache),
        Credit(R.string.credit_appimage, R.string.author_appimage, R.string.lic_mit).takeIf { !Host.windows },
        Credit(R.string.credit_blu_point, R.string.author_gl0ttis, R.string.lic_mit),
        Credit(R.string.credit_ddd_bypass, R.string.author_gl0ttis, R.string.lic_mit),
        Credit(R.string.credit_python, R.string.author_python, R.string.lic_psf).takeIf { Host.windows },
        Credit(R.string.credit_chiaki, R.string.author_chiaki, R.string.lic_agpl3),
        Credit(R.string.credit_compose_multiplatform, R.string.author_jetbrains, R.string.lic_apache),
        Credit(R.string.credit_coroutines, R.string.author_jetbrains, R.string.lic_apache),
        Credit(R.string.credit_elfldr, R.string.author_ps5_payload_dev, R.string.lic_gpl3),
        Credit(R.string.credit_ffmpeg, R.string.author_ffmpeg, R.string.lic_lgpl21_later),
        Credit(R.string.credit_kotlin, R.string.author_jetbrains, R.string.lic_apache),
        Credit(R.string.credit_material_icons, R.string.author_google, R.string.lic_apache),
        Credit(R.string.credit_mbedtls, R.string.author_mbedtls, R.string.lic_apache),
        Credit(R.string.credit_openjdk, R.string.author_openjdk, R.string.lic_gpl2_classpath),
        Credit(R.string.credit_playactor, R.string.author_playactor, R.string.lic_isc),
        Credit(R.string.credit_pldmgr, R.string.author_itsplk, R.string.lic_gpl3),
        Credit(R.string.credit_ps5upload_rp, R.string.author_ps5upload, R.string.lic_gpl3),
        Credit(R.string.credit_serialization, R.string.author_jetbrains, R.string.lic_apache),
        Credit(R.string.credit_skia, R.string.author_google, R.string.lic_bsd3),
    )
}
