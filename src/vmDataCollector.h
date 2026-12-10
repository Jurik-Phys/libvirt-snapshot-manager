// Begin vmDataCollector.h

#ifndef VMDATACOLLECTOR_H
#define VMDATACOLLECTOR_H

#include <QDir>
#include <QSet>
#include <QTimer>
#include <QThread>
#include <QProcess>
#include <QtEndian>
#include <QUuid>
#include <QEventLoop>
#include <QFileInfo>
#include <QMessageBox>
#include <QDomDocument>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QTextDocumentFragment>
#include "vmDataStructs.h"
#include "osInfoProvider.h"

class VmDataCollector : public QObject {

    Q_OBJECT

    public:
        VmDataCollector(QWidget* parent = nullptr);
        VmDataCollector(const VMachine& vm, QWidget* parent = nullptr);
        ~VmDataCollector();

        VMachine getVmFullInfo();
        VMachine getVmShortInfo(const QString& uuid, bool* isOk = nullptr);
        QString getNodeName(const QString& imageFullName);
        QString getNodeUuid(const QString& imageFullName, bool isRoot = false);
        QString getNextBlockDevice(const QString& vmName,
                                                        const QString& busType);

        void stopVmDataCollectByTimer(const QString& vmName);
        void startVmDataCollectByTimer(const QString& vmName);
        bool isDataCollectByTimer(const QString& vmName);

        void vmListStartTimer();
        void vmListStopTimer();
        void vmGeneralInfoStartTimer(const VMachine&);
        void vmGeneralInfoStartTimer();

        void vmGeneralInfoStopTimer();
        QVector<VMachine> getVmList(bool* isOk);

        void getSnapshotXmlInfo(ChainNode&);

        // *** Write VM & Snapshot info *** //
        void writeVmTitle(const QString& vm_uuid, const QString& vmTitle);
        void writeVmDescription(const QString& vm_uuid, const QString& vmDesc);
        void writeSnapTitle(const QStringList& uuid,
                                                   const QStringList& snapInfo);
        void writeSnapDescription(const QStringList& uuid,
                                                   const QStringList& snapInfo);
        void rmSnapshotXmlElement(const QStringList& uuid);

        void setData(const VMachine& vm);

    public slots:
        void process();
        void onRequestVmOsInfoUpdate();
        // *** Write VM libInfoOs Id to Xml *** //
        void onRequestVmOsXmlInfoClear();
        void onRequestVmOsXmlInfoUpdate(const OsInfo&);
        // *** Write VM ram size (in KiB) to Xml *** //
        void onRequestVmRamXmlUpdate(const long int&);
        // *** Write new VM cpu topology & model to Xml *** //
        void onRequestVmCpuInfoXmlUpdate(const uint& sockets,
                                         const uint& cores,
                                         const uint& threads,
                                         const QString vmCpuModel);

    signals:
        void finished(const VMachine&);
        void errorMsg(const QString& title, const QString& message);
        void vmListReady(const QVector<VMachine> newVmList);
        void newVmInfoReady(const VMachine&);
        void snapChainDataLoading(int percent);

    private:
        VMachine m_vm;
        const QString m_libVirtConnectURI = "qemu:///system";
        VMachine getVmFullInfo(const VMachine& vm);
        QDomDocument getVmXml(const QString& vmUuid);
        void pushVmXml(const QDomDocument& vmXmlDoc);
        void setSnapChainData(VMachine& vm);
        void setChildrenData(VMachine& vm);
        bool isVMachineImage(const QString& imageFullName);
        void loadVmImagesRawInfoOverQEMU(QVector<VmImageRawInfo>&,
                                            const QStringList& snapDirectories,
                                            const QStringList& mountStorages,
                                            bool* isOkLoadRawInfo);
        QVector<VmImageRawInfo> rmExtBackingInfo(const QVector<VmImageRawInfo>&,
                                              const QStringList& mountStorages);
        QString getBackFullNameQEMU(const VmImageRawInfo&,
                                  QHash<QString, QString>& backFullNamesCache,
                                  QString& backingFail, bool& isOkBackFullName);
        void updateBackFullNamesCache(const QByteArray& qemuImgOut,
                                   QHash<QString, QString>& backFullNamesCache);
        QByteArray getQemuImgBackingChain(const QString& fullFileName,
                                                          QString& backingFail);
        QString getBackFullNameFromQemuImgChain(const QByteArray& qemuImgOut);
        QString getBackFullNameFromCache(const VmImageRawInfo&,
                                                      QHash<QString, QString>&);
        bool isEqualFileNamePattern(const QString& imageFullNameA,
                                                 const QString& imageFullNameB);
        bool isEqualAbsolutePath(const QString& imageFullNameA,
                                                 const QString& imageFullNameB);
        QString getBackFullNameFast(const QString& fullFileName);
        QString getRootFullName(const QString& fileFullName);
        QString getRootVirtSize(const QString& fileFullName);
        void refreshStoragePools(const QStringList& poolList);
        QVector<VmImageRawInfo> m_vmImagesRawInfo;
        int getFileNameId(const QString& imgFileName);
        QString getFileFullName(const QString& basePath, const QString& fName);
        QString getFileNamePattern(const QString& fileFullName);
        QStringList getMountImageNamePatterns(const QStringList& mountStorages);
        QStringList filterFilesByImageNamePatterns(
                                         const QStringList& basePathFiles,
                                         const QStringList& mntImgsNamePattern);
        QStringList sortVmFilesByCreateTime(const QString& snapshotsDir,
                                            const QStringList& basePathVmFiles);
        QVector<QDateTime> getVmFilesCreationTime(const QStringList& vmFiles);
        bool checkExtBackChainFiles(const QVector<VmImageRawInfo>& imgsRawInfo,
                                                    const QString& backingFile);
        bool checkBackingFile(const QVector<VmImageRawInfo>& imgsRawInfo,
                                                    const QString& backingFile);
        bool checkNodeFilesCount(const QVector<VmImageRawInfo>& imgsRawInfo,
                                const QStringList& mountStorages);
        QSet<int> getIdSet(const QVector<VmImageRawInfo>& imgsRawInfo);
        bool checkImageExistsAndReadble(const QString& fileFullName);
        bool checkImageExistsAndReadbleByVirsh(const QString& fileFullName);
        QWidget* parentWindow;
        QTimer*  m_getListTimer;
        QTimer*  m_getActualVmGeneralInfoTimer;
        OsInfoProvider* m_osInfoProvider;
        void vmListSender();
        void selectedVmActualInfoSender();

        QDomElement findOrCreateElement(QDomDocument& doc, QDomElement& parent,
                                                            const QString& tag);
        QDomElement findOrCreateSnapshotElement(QDomDocument& doc,
                               QDomElement& snapInfo, const QString& snap_uuid);

        void writeQDomElementText(QDomDocument& doc, QDomElement& el,
                                                          const QString& value);
        QStringList getExtMountStorages(const QVector<VmImageRawInfo>&,
                                              const QStringList& mountStorages);
        QStringList getPoolList();
        QString getVirtSize(const QString& imageFullName,
                                                   const QStringList& poolList);
        QString getVmCpuTopology(const QDomElement& vmXml);
        QString getVmCpuModel(const QDomElement& vmXml);
        QString getVmMachineType(const QDomElement& vmXml);
        QDomDocument getDomCapabilitiesXml(const QString& machine);
        QString getVmMaxCpu(const QString& machine);
};

#endif
// End vmDataCollector.h
