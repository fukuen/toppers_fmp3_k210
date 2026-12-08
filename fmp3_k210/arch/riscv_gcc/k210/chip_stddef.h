/*
 *    t_stddef.hのチップ依存部（PolarFire SoC 用）
 *
 *  このヘッダファイルは，target_stddef.h（または，そこからインクルード
 *  されるファイル）のみからインクルードされる．他のファイルから直接イ
 *  ンクルードしてはならない．
 * 
 *  $Id: chip_stddef.h 117 2018-12-21 08:59:55Z ertl-honda $
 */

#ifndef TOPPERS_CHIP_STDDEF_H
#define TOPPERS_CHIP_STDDEF_H

/*
 *  ターゲットを識別するためのマクロの定義
 */
#define TOPPERS_K210_CHIP    /* チップ略称 */

/*
 *  K210 は非キャッシュ SRAM の AMO/LR-SC が壊れているため，シングル
 *  コア構成ではカーネル内のロックに原子命令を使わない．
 *  （すべて CPU ロック状態で取得されるため，単一コアでは競合しない）
 */
#define TOPPERS_K210_SINGLE_CORE

/*
 *  開発環境で共通な定義
 */
#ifndef TOPPERS_MACRO_ONLY
#include <stdint.h>
#endif /* TOPPERS_MACRO_ONLY */

#define TOPPERS_STDFLOAT_TYPE1
#include "tool_stddef.h"

/*
 *  コアで共通な定義
 */
#include "core_stddef.h"

#endif /* TOPPERS_CHIP_STDDEF_H */
