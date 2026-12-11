//----------------------------------------------------------------------------
// 版权声明：本程序模块属于金证微内核架构平台(KMAP)的一部分
//           金证科技股份有限公司  版权所有
//
// 文件名称：maCliFixMgr.h
// 模块名称：微架构Fix引擎运行的管理接口
// 模块描述：用于管理Fix引擎接入运行的管理控制及监控功能
// 开发作者：何万刚
// 创建日期：2020-04-13
// 模块版本：001.000.000
//----------------------------------------------------------------------------
// 修改日期      版本          作者            备注
//----------------------------------------------------------------------------
// 2020-04-13    001.000.000   何万刚          原创
//----------------------------------------------------------------------------
#if !defined(__MA_CLI_FIX_MGR_H__)
#define __MA_CLI_FIX_MGR_H__
#include "maCliFixEng.h"

// Fix管理dll/so导出函数原型
#if defined(MA_CLI_FIX_MGR_EXPORTS)
  #ifdef __cplusplus
  extern "C"{
  #endif
    int MACLIFIXAPI CreateCliFixMgrSpi(void **p_ppclSpi, void *p_pclApi);
    int MACLIFIXAPI ReleaseCliFixMgrSpi(void *p_pclSpi);
  #ifdef __cplusplus
  }
  #endif
#endif

BGN_NAMESPACE_MACLI
class ICliFixMgrSpi
{
public:
  virtual int OnMonitor(unsigned char *p_pszData, int p_nDataLen) = 0;
  virtual int OnMessage(int p_iDate, int p_iTime, unsigned int p_iPid, unsigned int p_iTid, int p_iMsgCode, int p_iMsgLevel, const char *p_pszMsgText) = 0;
};

class ICliFixMgrApi
{
public:
  // 初始化与反初始化
  virtual int Initialize(void) = 0;
  virtual int Uninitialize(void) = 0;

  // Fix引擎模块
  virtual const char* GetModule(void) = 0;
  virtual int SetModule(const char* p_pszModule) = 0;
  virtual bool CheckModule(void) = 0;

  // Fix引擎运行
  virtual bool IsRunning(void) = 0;
  virtual unsigned int GetPid(void) = 0;
  virtual int Startup(const char *p_pszConfigFile) = 0;
  virtual int Shutdown(void) = 0;
  virtual int Attach(unsigned int p_uiPid) = 0;

  // 错误信息
  virtual const char* GetLastErrorText(void) = 0;
};

END_NAMESPACE_MACLI

#endif  // __MA_CLI_FIX_MGR_H__
