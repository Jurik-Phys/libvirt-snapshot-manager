// Begin vmDataCollector.cpp

#include "vmDataCollector.h"

VmDataCollector::VmDataCollector(QWidget* parent) : parentWindow(parent){
    // *** Таймер обновления списка виртуальных машин *** //
    m_getListTimer = new QTimer(this);
    m_getListTimer->setInterval(1000);
    QObject::connect(m_getListTimer, &QTimer::timeout,
                                          this, &VmDataCollector::vmListSender);

    // *** Таймер забора общей информации о ВМ *** //
    m_getActualVmGeneralInfoTimer = new QTimer(this);
    m_getActualVmGeneralInfoTimer->setInterval(1000);
    QObject::connect(m_getActualVmGeneralInfoTimer, &QTimer::timeout,
                            this, &VmDataCollector::selectedVmActualInfoSender);

    // *** Провайдер информации об операционной системе *** //
    m_osInfoProvider = new OsInfoProvider(this);
}

VmDataCollector::VmDataCollector(const VMachine& vm, QWidget* parent) {
    parentWindow = parent;
    m_vm = vm;
    m_osInfoProvider = new OsInfoProvider(this);
}

VmDataCollector::~VmDataCollector(){
}

// Вектор из {name, uuid, state}
QVector<VMachine> VmDataCollector::getVmList(bool* isOk){
    QVector<VMachine> vmList;
    QVector<VMachine> uuidVmList;

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("LANG", "C.UTF-8");

    QProcess process;
    process.setProcessEnvironment(env);
    QEventLoop loop;

    bool stepOneDone = false;
    QObject::connect(&process, &QProcess::finished,
        [&](int, QProcess::ExitStatus){
            // Разбор вывода в finished, а не в readyReadStandardOutput т.к.,
            // вторая команда для получения uuid выдаёт информацию порциями,
            // что может привести к пропускам в данных, если не использовать
            // буфер для наколпения вывода. Данный способ проще в реализации.
            QString output = process.readAllStandardOutput();
            if (!stepOneDone){
                stepOneDone = true;

                // Разбиваем на строки и сохраняем реузльтат первой команды
                QStringList outputLines = output.split('\n',Qt::SkipEmptyParts);
                for (int i = 0; i < outputLines.size(); ++i){
                    // Skip table header
                    if (i > 1){
                        VMachine vm;
                        QString line = outputLines[i].trimmed()
                                   .replace(QRegularExpression("\\s{2,}"), " ");
                        QStringList parts = line.split(" ");
                        if (parts.size() >=3){
                            vm.name  = parts[1];
                            // ***  Состояние VM бывает следующих видов:  *** //
                            // running, idle, paused, in shutdown, shut off,  //
                            // crashed, pmsuspended. Видно, что разеделение   //
                            // строки на пробелы столкнётся с развилкой для   //
                            // случаев "shut off" и "in shutdown".            //
                            //  http://libvirt.org/manpages/virsh.html#list   //
                            // ********************************************** //
                            if (parts[2] == "shut" || parts[2] == "in"){
                                vm.state = parts[2] + " " + parts[3];
                                vm.title = parts.mid(4).join(" ");
                            }
                            else {
                                vm.state = parts[2];
                                vm.title = parts.mid(3).join(" ");
                            }
                        }
                        vmList.append(vm);
                    }
                }

                // Запуск второго этапа получени uuid виртуальных машин
                process.start("virsh", {"--connect=" + m_libVirtConnectURI,
                                          "list", "--all", "--uuid", "--name"});
            }
            else{
                // *** Обработка всего стандартного вывода второй команды *** //
                QStringList outputLines = output.split('\n',Qt::SkipEmptyParts);
                for (int i = 0; i < outputLines.size(); ++i){
                    QStringList line = outputLines[i].split(" ");
                    VMachine vm;
                    vm.name = line[1];
                    vm.uuid = line[0];
                    uuidVmList.append(vm);
                }

                // В общем случае, между двумя запросами информации число VM
                // может измениться из-за добавления/удаления машин через
                // внешние инструменты virsh/virt-manager и т.д.
                //
                // Предлагается маркировать такой случай для прниятия решения
                // об учёте или не учёте величины
                if (isOk != nullptr){
                    if (vmList.size() != uuidVmList.size()){
                        *isOk = false;
                        vmList.clear();
                    }
                    else {
                        *isOk = true;
                        // *** Слияние информации об uuid VM *** //
                        for (int i = 0; i < vmList.size(); ++i){
                            // *** Очерёдность VM не гарантирована *** //
                            for (int j = 0; j < vmList.size(); ++j){
                                if (vmList[i].name == uuidVmList[j].name){
                                    vmList[i].uuid = uuidVmList[j].uuid;
                                }
                            }
                        }
                    }
                }
                else {
                    vmList.clear();
                }
                loop.quit();
            }
        });

    process.start("virsh", {"--connect=" + m_libVirtConnectURI,
            "list", "--all", "--title"});
    loop.exec();
    return vmList;
}

VMachine VmDataCollector::getVmShortInfo(const QString& uuid, bool* isOk){
    if (isOk != nullptr) {
        *isOk = true;
    }
    VMachine vm;

    // Virtual machine information from XML
    QDomDocument vmXmlDoc = getVmXml(uuid);
    // *** Если ответ пустой, значит VM  с запрошенным uuid не существует *** //
    if (vmXmlDoc.isNull()){
        if (isOk != nullptr) {
            *isOk = false;
        }
        vm.uuid = "";
        vm.name = "";
        return vm;
    }

    QDomElement vmXml = vmXmlDoc.documentElement();
    vm.uuid = uuid;
    vm.name = vmXml.firstChildElement("name").text();
    vm.title = vmXml.firstChildElement("title").text();
    vm.description = vmXml.firstChildElement("description").text();
    vm.ram = vmXml.firstChildElement("memory").text()
                    + " " + vmXml.firstChildElement("memory").attribute("unit");
    QString incomeOsId = vmXml.firstChildElement("metadata")
                                    .firstChildElement("libosinfo:libosinfo")
                                        .firstChildElement("libosinfo:os")
                                            .attribute("id");

    // *** Необходимо для обработки изначально пустого поля *** //
    if (incomeOsId == ""){
        incomeOsId = "Null";
    }

    // *** Из xml описания VM приходит новый id операционной системы *** //
    if (incomeOsId != m_vm.os.id){
        // *** Во входящих данных нет id *** //
        if (incomeOsId == "Null"){
            vm.os.name   = "Not specified";
            vm.os.id     = "";
            vm.os.ram    = "";
            vm.os.vendor = "";
        }
        else {
            vm.os = m_osInfoProvider->getOsInfoByOsId(incomeOsId);
            // *** id во входящих данных есть, но этот id *** //
            //     не изестен текущей libosinfo-db.           //
            //     Вывод пользователю самого id.              //
            if (vm.os.name.isEmpty()){
                vm.os.name = "N/A: " + vm.os.id;
            }
        }
        if (vm.os.id.isEmpty()){
        }
        // *** Чтобы каждый раз при получении нового osId не производить *** //
        //     поиск по всей базе libOsInfo в поисках имени VM, можно        //
        //     сохранить его id и  обновлять имя только, когда будут         //
        //     изменения в osId (первый запуск или изменения свойств VM.     //
        m_vm.os = vm.os;
    }
    else {
        // *** Обновление не требуется, возвращем прежние данные *** //
        vm.os = m_vm.os;
    }

    vm.cpu["topology"] = getVmCpuTopology(vmXml);
    vm.cpu["model"] = getVmCpuModel(vmXml);

    vm.machine = getVmMachineType(vmXml);
    vm.cpu["max"] = getVmMaxCpu(vm.machine);

    // *** Флаг наличия проблем при чтении информации о дисках ВМ *** //
    vm.storageDataError = false;

    QDomElement devices = vmXml.firstChildElement("devices");
    QDomNodeList diskNodes  = devices.elementsByTagName("disk");
    for (int i = 0; i < diskNodes.count(); ++i){
        QDomElement diskNode = diskNodes.item(i).toElement();
        if ((diskNode.attribute("type") == "file")
                                    && (diskNode.attribute("device") == "disk"))
        {
            if (diskNode.firstChildElement("driver").attribute("type")=="qcow2")
            {
                QString mountStorage = diskNode.firstChildElement("source")
                                                            .attribute("file");
                // Точка монтирования может являться символической ссылкой,
                // необходимо это проверить и разрешить путь при необходимости
                QFileInfo file(mountStorage);
                bool mountStorageErrorFlag = false;
                if (!file.exists()){
                    emit errorMsg("File access error",
                        "Please check your access to the storage file:\n"
                        + QString(" - File name: ") + QFileInfo(mountStorage)
                                                                .fileName()+"\n"
                        + QString(" - Base path: ") + QFileInfo(mountStorage)
                                                               .absolutePath());
                    if (isOk != nullptr) {
                        *isOk = false;
                    }
                    mountStorageErrorFlag = true;
                }

                if (file.isSymLink()){
                    mountStorage = QFileInfo(mountStorage).absolutePath() +"/"+
                                 QFileInfo(file.canonicalFilePath()).fileName();
                }

                if (mountStorageErrorFlag == true){
                    vm.mountStorages.push_back("[x] " + mountStorage);
                }
                else {
                    vm.mountStorages.push_back(mountStorage);
                }

                // *** Загрузка данных о "bus type" для mountStorage *** //
                QString busType = diskNode.firstChildElement("target")
                                                              .attribute("bus");
                vm.driveBusTypes.push_back(busType);

                // *** Загрузка данных о "dev name" для mount Stroage *** //
                QString devName = diskNode.firstChildElement("target")
                                                              .attribute("dev");
                vm.driveDevNames.push_back(devName);

                // *** Установка каталога цепочки сохранения состояния *** //
                QString snapshotsDir = QFileInfo(mountStorage).absolutePath();
                vm.snapshotsDirs.push_back(snapshotsDir);
            }
        }
    }

    // В одном каталоге может быть несколько цепочек сохранения состояний,
    // читать дважды информацию о файлах для каждой цепочки сохранения не надо
    // Оставляем только уникальные каталоги цепочек сохранения
    QSet<QString> uniqueSet;
    for (int i = 0; i < vm.snapshotsDirs.size(); ++i){
        uniqueSet.insert(vm.snapshotsDirs[i]);
    }
    vm.snapshotsDirs = uniqueSet.values();

    return vm;
}

VMachine VmDataCollector::getVmFullInfo(const VMachine& vmIn){

    bool isOkLoadShortInfo = true;
    VMachine vm = getVmShortInfo(vmIn.uuid, &isOkLoadShortInfo);
    vm.state = vmIn.state;

    // *** Отмена работы со снапшотами при ошибке загрузки данных *** //
    if (!isOkLoadShortInfo){
        return vm;
    }

    // *** Загрузка данных о qcow2 файлах, из каталогов сохранения *** //
    //     цепочек состояний, с помощью утилиты qemu-img               //
    // *************************************************************** //
    m_vmImagesRawInfo.clear();
    QVector<VmImageRawInfo> vmImagesRawInfo;
    bool isOkLoadRawInfo = true;
    loadVmImagesRawInfoOverQEMU(vmImagesRawInfo, vm.snapshotsDirs,
                                            vm.mountStorages, &isOkLoadRawInfo);
    if (!isOkLoadRawInfo){
            return vm;
    }

    // *** Проверка на наличие вновь примонтированных хранилищ *** //
    // > Теория. Вновь примонтированными считаются хранилища,      //
    //   у которых в соседях есть хранилища с id, а у самих id     //
    //   отсутсвует. Например, к виртуальной машине добавили диск  //
    //   через VirtManager или иным образом.                       //
    //                                                             //
    // > Проблема добавленные извне файлы проблематично встрочить  //
    //   в уже существующую систему снапшотов. Самый беспроблемый  //
    //   подход состоит в том, чтобы добавляемый диск "размножить" //
    //   на все существующие узлы дерева сохранений, но это надо   //
    //   сделать даже при просмотре информации, что очень криво.   //
    //                                                             //
    // > Решение. На данном этапе надо реализовать запрет          //
    //   на внешнее добавление дисков в какой-либо снапшот,        //
    //   технически можно добавлять хранилища только в корень      //
    //   цепочки сохранения (т.е., необходимо удалить все снапшоты //
    //   и тогда с помощью внешних утилит добавить хранилище),     //
    //   а затем уже строить новое дерево сохранений.              //
    //                                                             //
    // > Далее. Реализовать добавление/удаление дисков виртуальной //
    //   машины из программы с синхронизацией числа дисков по всем //
    //   точкам сохранения (добавление/удаление backing фалов)     //
    //                                                             //
    // > Добавление/удаление дисков виртуальной машины реализовано //
    // *********************************************************** //

    QStringList extMountedStorages;
    extMountedStorages = getExtMountStorages(vmImagesRawInfo, vm.mountStorages);
    if (extMountedStorages.size() > 0){
        QString extMountStorageStr;
        for (int i = 0; i < extMountedStorages.size(); ++i){
            QString problemImage = extMountedStorages[i];
            extMountStorageStr +=
                        QString("\n - File name: ") + QFileInfo(problemImage)
                                                                .fileName()+"\n"
                      + QString(" - Base path: ") + QFileInfo(problemImage)
                                                               .absolutePath();
        }

        emit errorMsg("Mounted file error",
               "Error. An external attachment the storages has been detected.\n"
                "External attachment within snapshot tree are not allowed."
                   + extMountStorageStr + "\nSnapshot tree build canceled!\n"
               "Try to remove these storage devices from the virtual machine.");
        return vm;
    }

    m_vmImagesRawInfo = vmImagesRawInfo;

    // *** Проверка наличия примонтированных файлов в списке файлов *** //
    // > Актуально для случая единственного примонтированного файла     //
    //   без цепочки сохранения и отсутсвии прав доступа на чтение      //
    //   у данной программы. Виртуальная машина будет работать,         //
    //   а дерево снапшотов не построится т.к., к файлу нет доступа.    //
    //                                                                  //
    // > Проверка должна проводится по черновым данным т.к., после      //
    //   rmExtBackingInfo(), если где-то была "потеря", то отбросится   //
    //   вся цепочка вплоть до актуальной точки монтирования на дальней //
    //   ветке дерева сохранения состояний.                             //
    // **************************************************************** //

    for (int i = 0; i < vm.mountStorages.size(); ++i){
        int isLostMountFile = true;
        for (int j = 0; j < vmImagesRawInfo.size(); ++j){
            if (vm.mountStorages[i] == vmImagesRawInfo[j].imageFullName){
                isLostMountFile = false;
                break;
            }
        }

        if (isLostMountFile){
            emit errorMsg("File access error",
                "Please check your access to the VM image file:\n"
                    + QString(" - File name: ")
                        + QFileInfo(vm.mountStorages[i]).fileName()+"\n"
                    + QString(" - Base path: ")
                        + QFileInfo(vm.mountStorages[i]).absolutePath());
            return vm;
        }
    }

    // *** Пропуск действий, если ранее был получен пустой ответ *** //
    //     Пустым ответ приходит, когда в rmExtBackingInfo() есть    //
    //     потери файлов, ожидаемых в цепочке сохранения состяний.   //
    // ************************************************************* //
    if (m_vmImagesRawInfo.size() == 0){
        return vm;
    }

    // Определение корневых файлов для каждой цепочки сохранения
    for (int i = 0; i < vm.mountStorages.size(); ++i){
        vm.rootFullName.push_back(getRootFullName(vm.mountStorages[i]));
    }

    // Определение виртуального (внутреннего) размера хранилищ данных
    for (int i = 0; i < vm.mountStorages.size(); ++i){
        vm.rootVirtSizes.push_back(getRootVirtSize(vm.rootFullName[i]));
    }

    // Построение цепочек сохранённых состояний
    setSnapChainData(vm);

    // Заполнение данных о потомках каждого узла
    // (необходимо для реализации удаления узла внутри цепочки)
    setChildrenData(vm);

    return vm;
}

QDomDocument VmDataCollector::getVmXml(const QString& uuid){
    QDomDocument vmXmlDoc;

    QEventLoop loop;
    QProcess process;

    QObject::connect(&process, &QProcess::finished, [&](){

            QString output = process.readAllStandardOutput();
            if (!vmXmlDoc.setContent(output)) {
                // *** Ошибка парсинга, возврат пустого документа *** //
                vmXmlDoc.clear();
            }
            loop.quit();
        });

    process.start("virsh", {"--connect=" + m_libVirtConnectURI,
                                                              "dumpxml", uuid});
    loop.exec();

    return vmXmlDoc;
}

void VmDataCollector::setSnapChainData(VMachine& vm){

    // Данные для корневой точки;
    int id = 1;
    int parentId = -1;
    while (true){
        ChainNode node;
        node.imagesType = "work";
        bool usedVmUUID = false;
        int rootStoragesCounter = 0;
        for (int mntIdx = 0; mntIdx  < vm.mountStorages.size(); ++mntIdx){
            // Формирование корневого узла в цепочке сохранений;
            if (parentId == -1){
                rootStoragesCounter++;
                node.id = id;
                node.parentId = parentId;
                node.imagesType = "active";
                // Если у диска есть потомки, то он не может быть изменён
                // т.е., выполняет роль хранителя состояния, снимка,
                // его тип "snap". По умолчанию тип состояния "work"
                QString imageFullName = vm.rootFullName[mntIdx];
                // Есть ли у корневого диска потомки?
                for (int i = 0; i < m_vmImagesRawInfo.size(); ++i){
                    if (imageFullName == m_vmImagesRawInfo[i].backFullName){
                        node.imagesType = "snap";
                        break;
                    }
                }
                node.imagesFullNames.push_back(imageFullName);
                node.backFullNames.push_back("None");

                // *** Проверка того, что в корне есть диск без id *** //
                // Если в одном из случаев не найден файл id, то надо  //
                // испльзовать vm.uuid, в противном случае использвать //
                // надо id файла. Таким образом, при удалении снапшота //
                // и перемещении N+1 на место корня, его UUID останется//
                // валидным.                                           //
                // *************************************************** //
                static const QRegularExpression re(R"(-id-(\d{10}))");
                QRegularExpressionMatch match = re.match(imageFullName);

                if (!match.hasMatch()){
                    usedVmUUID = true;
                }

                if (rootStoragesCounter == vm.mountStorages.size()){
                    node.uuid = getNodeUuid(imageFullName, usedVmUUID);
                    node.name = getNodeName(node.uuid);
                    rootStoragesCounter = 0;
                }
            }
            // Формирование всех остальных узлов в цепочке сохранений
            else {
                // Алгоритм:
                // 1. Фиксируется родитель (parentId) и идёт поиск его потомков.
                //    При нахождении информация о найденных потомках добавляется
                //    в узел, а из общего хранилища потомки удаляются.
                //    Далее повтор поиска иных потомков для того же родителя.
                // 2. Если потомки не найдены для (parentId), то начинается
                //    поиск потомков для следующего родителя (parentId + 1);
                // 3. Поиск прекращается, когда parentId будет больше id
                //    последнего рассчитываемого узла.

                id = vm.vmStateChain.size() + 1;
                QString parentImage = vm.vmStateChain[parentId - 1]
                                                       .imagesFullNames[mntIdx];
                for (int i = 0; i < m_vmImagesRawInfo.size(); ++i){
                    QString& backFullName = m_vmImagesRawInfo[i].backFullName;
                    QString& imageFullName = m_vmImagesRawInfo[i].imageFullName;

                    if (parentImage == backFullName ){
                        // *** Для случая произвольной сортировки файлов *** //
                        // условие того, что "backing file" рассматриваемого //
                        // файла совпадает с файлом родителя недостаточно,   //
                        // В данный момент может рассматриваться файл из     //
                        // другого узла сохранения, но с тем же родителем.   //
                        // Ошибочное включение его в текущий узел будет для  //
                        // программы фатальным шагом. В связи с этим будет   //
                        // ещё одна проверка на совпадение id узла, которое  //
                        // зафиксировано в названиях файла у текущего и уже  //
                        // существующего первого файла в imagesFullNames.    //
                        // Проверка актуальна для случая, когда первый файл  //
                        // уже был включён в создаваемый узел т.е., истинно  //
                        // условие "node.imagesFullNames.size() > 0"         //
                        // ************************************************* //

                        if (node.imagesFullNames.size() > 0){
                            QString nodeFileName = node.imagesFullNames.first();
                            int currentFileId = getFileNameId(imageFullName);
                            int nodeFileId = getFileNameId(nodeFileName);

                            // Если файл из другого т.е., с дргуим id        //
                            // в названии файла, то пропуск текущей итерации //
                            if (currentFileId != nodeFileId){
                                continue;
                            }
                        }

                        // Фиксируем некоторые параметры узла цепочки снапшотов
                        node.id = id;
                        node.parentId = parentId;

                        // Определение типа узла (work|snap)
                        // Если у диска есть потомки, то узел "snap"
                        for (int n = 0; n < m_vmImagesRawInfo.size(); ++n){
                            if (imageFullName
                                          == m_vmImagesRawInfo[n].backFullName){
                                node.imagesType = "snap";
                                break;
                            }
                        }

                        node.uuid = getNodeUuid(imageFullName);
                        node.name = getNodeName(node.uuid);

                        // Если точка без потомков (work) и совпадает с точкой
                        // монтирования к ВМ, то это активная рабочая точка
                        if (node.imagesType == "work"){
                            // Потомков нет и текущий диск примонтирован к ВМ
                            if (imageFullName == vm.mountStorages[mntIdx] ){
                                node.imagesType = "active";
                            }
                        }

                        // Фиксация найденных решений
                        node.imagesFullNames.push_back(imageFullName);
                        node.backFullNames.push_back(backFullName);

                        // Удаление найденного вхождения одного из mountStorage
                        // и переход к проверке следующего mountStorage
                        m_vmImagesRawInfo.removeAt(i);
                        break;
                    }
                }
               }
        }
        // Новый узел не сформирован, смена родителя
        if (node.imagesFullNames.size() == 0){
            parentId++;
            // Если после увеличения id родителя, его значение превышает число
            // элементов в цепочке состояний, то выходим из построения цепочки.
            if (parentId > vm.vmStateChain.size()){
                return;
            }
        } else {
            vm.vmStateChain.push_back(node);
            // qDebug() << "Добавление узла:";
            // qDebug() << "             id:" << id;
            // qDebug() << "       parentId:" << parentId;
        }

        // Change parentId after first node
        if (parentId == -1){
            parentId = 1;
        }
    }
}

void VmDataCollector::setChildrenData(VMachine &vm){
    // Установление childrenId
    for (int i = 0; i < vm.vmStateChain.size(); ++i){
        QStringList childrenFullNames;
        // Критерий "потомства": parentId узла указывает на id текущего узла.
        // Узел с таким свойством - потомок, сохраняем список imagesFullNames
        // таких списков для всех потомков
        for (int j = i + 1; j < vm.vmStateChain.size(); ++j){
            if (vm.vmStateChain[i].id == vm.vmStateChain[j].parentId){
                childrenFullNames = vm.vmStateChain[j].imagesFullNames;
                vm.vmStateChain[i].childrenImagesFullNames
                                                 .push_back(childrenFullNames);
            }
        }
    }
}

bool VmDataCollector::isVMachineImage(const QString& imageFullName){
    // Определение принадлежности файла к qcow2 по "Magic number"
    // https://www.ijrte.org/wp-content/uploads/papers/v8i5/E5606018520.pdf
    // 514649FB - магическое число qcow2 файлов (см. табл. 2)
    bool vmImage = false;

    QFile file(imageFullName);

    if (!file.open(QIODevice::ReadOnly)){
        // *** К одному из файлов в каталоге снапшотов нет доступа *** //
        return false;
    }

    QByteArray header = file.read(4);

    if (header == QByteArray::fromHex("514649FB")){
       vmImage = true;
    }

    return vmImage;
}

void VmDataCollector::loadVmImagesRawInfoOverQEMU(
                                       QVector<VmImageRawInfo>& vmImagesRawInfo,
                                             const QStringList& snapDirectories,
                                                     const QStringList& mntImgs,
                                                         bool* isOkLoadRawInfo){
    // *** Каталогов сохранения цепочек состояния может быть несколько *** //
    int progressCounter;

    for (int i = 0; i < snapDirectories.size(); ++i){
        QString snapshotsDir = snapDirectories[i];
        // *** Получение списка файлов из каталогов с цепочками состояний *** //
        QStringList bPathFiles = QDir(snapshotsDir).entryList(QDir::Files
                                | QDir::NoSymLinks | QDir::Hidden, QDir::Name);

        // *** Проверка доступности файлов в каталоге цепочки сохранения *** //
        // Файлы здесь всегда должны быть по логике работы программы.        //
        // ***************************************************************** //
        if (bPathFiles.size() == 0){
            qDebug() << "[EE] Error open directory:" << snapshotsDir;
            emit errorMsg("Directory access error",
                     "Please check your access to the directory:\n" + snapshotsDir);
            *isOkLoadRawInfo = false;
            return;
        }

        QStringList mntImgsNamePatterns = getMountImageNamePatterns(mntImgs);
        QStringList bPathVmFiles = filterFilesByImageNamePatterns(bPathFiles,
                                                           mntImgsNamePatterns);
        bPathVmFiles = sortVmFilesByCreateTime(snapshotsDir, bPathVmFiles);

        // *** В 'snapshotsDir' символические ссылки отбрасыаются: *** //
        // - симмволическая ссылка может вести в другой каталог,       //
        //   что вызовет "кашу" снапшотов;                             //
        // - если символическая ссылка ведёт на файл в текущем         //
        //   каталоге, то возникнет очевидный дубль qcow2 файлов.      //
        // Ссылки необходимо учитывать при определении 'mountStorage'  //
        // *********************************************************** //

        // *** Чтение данных из *.qcow2 через qemu-img - дорогая операция *** //
        // поэтому используется связка из "--backing-chain" и кеша запросов   //
        // ****************************************************************** //
        QHash<QString, QString> backFullNamesCache;
        backFullNamesCache.reserve(bPathVmFiles.size());

        int oldProgressCounterInDir = 0;
        // Загружаем информацию о qcow2 файлах из каталога цепочки сохранения
        for (int j = 0, vmDiskCount = -1; j < bPathVmFiles.size(); ++j){
            // *** В случае большого числа примонтированных файлов (n), *** //
            // а тажкже большого числа узлов в дереве снапшотов (m), число  //
            // используемых файлов возрастает до n*m, что может занять      //
            // ощутимое время при чтении данных с диска. Для удобства       //
            // вводится индикатор построения дерева снапшотов (по факту     //
            // индикатор чтения информации из qcow2 файлов (в процентах).   //
            // ************************************************************ //
            int progressCounterInDir = (100 * (j + 1) / bPathVmFiles.size());
            progressCounter =  i * 100 + progressCounterInDir;
            if (oldProgressCounterInDir != progressCounterInDir){
                int progressPercent = progressCounter / snapDirectories.size();
                emit snapChainDataLoading(progressPercent);
                oldProgressCounterInDir = progressCounterInDir;
            }

            QString fileFullName = getFileFullName(snapshotsDir,
                                                               bPathVmFiles[j]);

            // *** Проверка на возможность чтения файла c диска *** //
            if (!checkImageExistsAndReadble(fileFullName)){
                emit errorMsg("File access error",
                         "Please check your access to the file:\n"
                            + QString(" - File name: ") + bPathVmFiles[j] + "\n"
                            + QString(" - Base path: ") + snapshotsDir);
                *isOkLoadRawInfo = false;
                return;
            }

            // *** mntImgs.contains(fileFullName) отрабатывет случай, *** //
            // когда в виртуальной машине файлы недоступны для чтения     //
            // текущему пользователю.                                     //
            // ********************************************************** //
            if (isVMachineImage(fileFullName) || mntImgs.contains(fileFullName)){
                vmDiskCount++;
                QString backingFail;
                bool isOkBackFullName = true;
                VmImageRawInfo vmImageRawInfo;
                vmImageRawInfo.imageBasePath = snapshotsDir;
                vmImageRawInfo.imageFullName = fileFullName;
                vmImageRawInfo.backFullName =
                    getBackFullNameQEMU(vmImageRawInfo, backFullNamesCache,
                                                 backingFail, isOkBackFullName);

                // *** В getBackFullNameQEMU по факту выполняется команда *** //
                // qemu-img info -U --backing-chain --output=json <f.qcow2>   //
                // При отсутсвии хотя бы одного файла в цепочке снапшотов имя //
                // отсутствующего файла будет записано в backingFail, a флаг  //
                // isOkBackFullName будет установлен в false.                 //
                // Также в backingFail попадёт диск, к которому нет доступа,  //
                // но это может быть подкюченный к ВМ диск, что допустимо.    //
                // Такой случай не должен устанавливать флаг неудачной        //
                // загрузки и не должен вызывать всплывающее окно с ошибкой.  //
                // ********************************************************** //
                if (!isOkBackFullName && !mntImgs.contains(backingFail)){
                    emit errorMsg("File access error",
                        "Please check your access to the backing file:\n"
                            + QString(" - File name: ") + QFileInfo(backingFail)
                                                                .fileName()+"\n"
                            + QString(" - Base path: ") + QFileInfo(backingFail)
                                                               .absolutePath());
                    *isOkLoadRawInfo = false;
                    break;
                }

                // *** По факту здесь идёт поиск backing файлов для *** //
                // примонтированных файлов. Если к файлу нет доступа,   //
                // команда getBackFullNameQEMU() вернёт пустую строку.  //
                // Файлы с признаками                                   //
                // - 1. Существует                                      //
                // - 2. У файла нет id                                  //
                // - 3. Подключен к ВМ,                                 //
                // - 4. getBackFullNameQEMU вернуло пустую строку,      //
                // очевидно претендуют быть вершиной дерева снапшотов   //
                // т.е., не иметь backing файлов backFullName = "-1"    //
                // **************************************************** //
                if (vmImageRawInfo.backFullName.isEmpty()){
                    int id = getFileNameId(fileFullName);
                    if (id == -1 && mntImgs.contains(fileFullName)){
                        vmImageRawInfo.backFullName = "-1";
                    }
                }

                // *** backFullName может быть символической ссылкой *** //
                // на файл. Необходимо это проверить и разрешить путь.   //
                // Предполагается, что файл находится в этом же каталоге //
                // ***************************************************** //
                QFileInfo file(vmImageRawInfo.backFullName);
                if (file.isSymLink()){
                    vmImageRawInfo.backFullName = snapshotsDir +"/"+
                                     QFileInfo(file.canonicalFilePath()).fileName();
                }
                vmImagesRawInfo.push_back(vmImageRawInfo);
            }
        }
    }

    // *** Проверка числа файлов в снапшотах (актуально для "листьев") *** //
    if (!checkNodeFilesCount(vmImagesRawInfo, mntImgs)){
        vmImagesRawInfo.clear();
        *isOkLoadRawInfo = false;
    }
}

QStringList VmDataCollector::getMountImageNamePatterns(const QStringList& imgs){
    QStringList result;
    for (int i = 0; i < imgs.size(); ++i){
        result.push_back(getFileNamePattern(imgs[i]));
    }

    return result;
}

QString VmDataCollector::getFileNamePattern(const QString& fileFullName){
    QFileInfo f(fileFullName);
    QString baseFileName;

    if (fileFullName.split(".").last().toLower() == "qcow2"){
        baseFileName = f.completeBaseName();
    }
    else {
       baseFileName = f.fileName();
    }

    baseFileName.remove(QRegularExpression("-id-\\d+"));

    return baseFileName;
}

QStringList VmDataCollector::filterFilesByImageNamePatterns(
                                         const QStringList& basePathFiles,
                                         const QStringList& mntImgsNamePattern){
    QStringList basePathVmFiles;

    for (int i = 0; i < basePathFiles.size(); ++i ){
        for (int j = 0; j < mntImgsNamePattern.size(); ++j){
            if (basePathFiles[i].contains(mntImgsNamePattern[j])){
                basePathVmFiles.push_back(basePathFiles[i]);
                break;
            }
        }
    }

    return basePathVmFiles;
}

QStringList VmDataCollector::sortVmFilesByCreateTime(
                                                    const QString& snapshotsDir,
                                                    const QStringList& vmFiles){
    struct FileInfo {
        QDateTime creationTime;
        QString   fullName;
    };

    QStringList sortVmFilesByCreateTime;
    QStringList filesFName;

    for (int i = 0; i < vmFiles.size(); ++i){
        filesFName.push_back(getFileFullName(snapshotsDir, vmFiles[i]));
    }

    QVector<QDateTime> vmFilesCreationTime = getVmFilesCreationTime(filesFName);

    QVector<FileInfo> files;
    for (int i = 0; i < vmFiles.size(); ++i){
        FileInfo file;
        file.creationTime = vmFilesCreationTime[i];
        file.fullName = vmFiles[i];
        files.push_back(file);
    }

    std::sort(files.begin(), files.end(),
                                    [](const FileInfo& a, const FileInfo& b){
                                        return a.creationTime < b.creationTime;
                                    });

    for (auto it = files.rbegin(); it != files.rend(); ++it){
        sortVmFilesByCreateTime.push_back((*it).fullName);
    }

    return sortVmFilesByCreateTime;
}

QVector<QDateTime> VmDataCollector::getVmFilesCreationTime(const QStringList&
                                                                        vFiles){
    QVector<QDateTime> vmFilesCreationTime;

    for (int i = 0; i < vFiles.size(); ++i){
        QFileInfo fInfo(vFiles[i]);

        // *** Оказывается, далеко не во всех файловых системах доступна *** //
        // дата создания файла, при ошибке её получения isValid() ложно.     //
        // В качестве запасного варианта исползьуется дата модификации, мол, //
        // работа ведётся преимущественно с файлами на концах backing chain, //
        // а значит запросы от этих файлов будут максимально информативными, //
        // что позволит исключить повторные обращения к файлам.              //
        // ***************************************************************** //

        QDateTime creationTime = fInfo.birthTime();

        if (!creationTime.isValid()){
            creationTime = fInfo.lastModified();
        }

        vmFilesCreationTime.push_back(creationTime);
    }

    return vmFilesCreationTime;
}

QString VmDataCollector::getBackFullNameQEMU(const VmImageRawInfo& vmImgRawInf,
                                  QHash<QString, QString>& backFullNamesCache,
                                  QString& backingFail, bool& isOkBackFullName){
    QString backingFile = "-1";
    // *** qemu-img info -U --backing-chain --output=json <f.qcow2> *** //
    // При отсутсвии файла в цепочке сразу выдаёт его имя в stdErr.     //
    //      План такой, при наличии ошибки:                             //
    //      - isOkBackFullName = false;                                 //
    //      - возвращать backingFail                                    //
    // **************************************************************** //

    QString cacheBackingFile;
    cacheBackingFile = getBackFullNameFromCache(vmImgRawInf, backFullNamesCache);

    QString fname = QFileInfo(vmImgRawInf.imageFullName).fileName();
    if (!cacheBackingFile.isEmpty()){
        backingFile = cacheBackingFile;
    }
    else {
        // *** qemu-img info -U --backing-chain --output=json <f.qcow2> *** //
        QByteArray qemuImgOut;
        qemuImgOut = getQemuImgBackingChain(vmImgRawInf.imageFullName,
                                                                   backingFail);
        if (qemuImgOut.isEmpty()&& !backingFail.isEmpty()){
            isOkBackFullName = false;
        }
        backingFile = getBackFullNameFromQemuImgChain(qemuImgOut);

        if (!backingFile.isEmpty()){

            // *** backingFile может оказаться с шаблоном имени, отличным *** //
            // от шаблона имени imageFullName. Это является признаком наличия //
            // у данного файла предыдущей цепочки сохранения т.е., вручную    //
            // или иными способами созданной последовательности qcow2 файлов. //
            //     Такую последовательность оставляем за рамкамми работы со   //
            // снапшотами. В начальный узел войдёт только образ, у которого   //
            // сохраняется паттерн в имени, характерный для смонтированного   //
            // к ВМ диска.                                                    //
            //     Для того, чтобы скрыть от программы ранее существовавшую   //
            // последовательность сохранений, текущему imageFullName          //
            // назначается флаг отсутствия backing файлов т.е., "-1"          //
            // *************************************************************  //
            if (!isEqualFileNamePattern(vmImgRawInf.imageFullName,backingFile)){
                backingFile = "-1";
            }

            // *** При ошибке парсинга backingFile будет пустым, парсинг *** //
            // парсинг qemuImgOut в updateBackFullNamesCache() аналогично    //
            // даст тот же пустой результат, который нет смысла кешировать.  //
            // ************************************************************* //
            updateBackFullNamesCache(qemuImgOut, backFullNamesCache);
        }
    }

    return backingFile;
}

QByteArray VmDataCollector::getQemuImgBackingChain(const QString& fullFileName,
                                                          QString& backingFail){
    QByteArray qemuImgOut, qemuImgErr;

    QEventLoop loop;
    QProcessEnvironment env;
    env.insert("LANG", "C.UTF-8");

    QProcess process;
    process.setProcessEnvironment(env);

    QObject::connect(&process, &QProcess::finished, &loop, &QEventLoop::quit);
    QObject::connect(&process, &QProcess::readyReadStandardOutput,
                            [&](){
                                qemuImgOut += process.readAllStandardOutput();
                            });
    QObject::connect(&process, &QProcess::readyReadStandardError,
                            [&]() {
                                qemuImgErr += process.readAllStandardError();
                            });

    process.start("qemu-img", {"info", "-U", "--backing-chain", "--output=json",
                                                                 fullFileName});
    loop.exec(); // qemu-img отработал, весь stdout & stderr получен *** //

    if (!qemuImgErr.isEmpty()){
        backingFail = QString(qemuImgErr).split('\'')[1];
        return QByteArray();
    }

    return qemuImgOut;
}

void VmDataCollector::updateBackFullNamesCache(const QByteArray& qemuImgOut,
                                   QHash<QString, QString>& backFullNamesCache){

    QJsonParseError error;
    QJsonDocument doc = QJsonDocument::fromJson(qemuImgOut, &error);

    if (error.error != QJsonParseError::NoError){
        qDebug() << "[EE] JSON parse error:" << error.errorString();
        return;
    }

    if (!doc.isArray()){
        qDebug() << "[EE] QEMU output error. Expected JSON array";
        return;
    }

    QJsonArray backingChainAray = doc.array();

    for (int i = 0; i < backingChainAray.size(); ++i){
        QJsonObject fileObj = backingChainAray[i].toObject();
        // *** Важный момент по поводу формата возвращаемого имени файла *** //
        //     - qemu-img info -U --backing-chain --output=json \            //
        //                               /var/lib/libvirt/images/fname.qcow2 //
        //     - вернёт: "filename": "/var/lib/libvirt/images/fname.qcow2";  //
        //     - qemu-img info -U --backing-chain --output=json fname.qcow2  //
        //     - вернёт: "filename": "fname.qcow2";                          //
        //     Поэтому в кеше будем приводить к fname.qcow2                  //
        // ***************************************************************** //
        QString rawKey = fileObj["filename"].toString();
        QString key = QFileInfo(rawKey).fileName();
        QString val = fileObj["full-backing-filename"].toString();

        if (!backFullNamesCache.contains(key)){
            // *** backingFile может оказаться с шаблоном имени, отличным *** //
            // от шаблона имени imageFullName. Это является признаком наличия //
            // у данного файла предыдущей цепочки сохранения т.е., вручную    //
            // или иными способами созданной последовательности qcow2 файлов. //
            //     Такую последовательность оставляем за рамкамми работы со   //
            // снапшотами. В начальный узел войдёт только образ, у которого   //
            // сохраняется паттерн в имени, характерный для смонтированного   //
            // к ВМ диска.                                                    //
            //     Для того, чтобы скрыть от программы ранее существовавшую   //
            // последовательность сохранений, текущему imageFullName          //
            // назначается флаг отсутствия backing файлов т.е., "-1"          //
            // *************************************************************  //
            if (!isEqualFileNamePattern(rawKey, val)){
                val = "-1";
            }

            if (val.isEmpty()){
                val = "-1";
            }
            backFullNamesCache.insert(key, val);
        }
    }
}

bool VmDataCollector::isEqualFileNamePattern(const QString& imageFullName,
                                            const QString& backingFileFullName){
    bool isEqNamePattern = true;
    QString imgPattern, bckPattern;

    imgPattern = getFileNamePattern(imageFullName);
    bckPattern = getFileNamePattern(backingFileFullName);

    if (imgPattern != bckPattern){
        isEqNamePattern = false;
    }

    return isEqNamePattern;
}

bool VmDataCollector::isEqualAbsolutePath(const QString& imageFullNameA,
                                                 const QString& imageFullNameB){
    bool isEqualAsolutePath = true;

    QString absPathA = QFileInfo(imageFullNameA).absolutePath();
    QString absPathB = QFileInfo(imageFullNameB).absolutePath();

    if (absPathA != absPathB){
        isEqualAsolutePath = false;
    }

    return isEqualAsolutePath;
}

QString VmDataCollector::getBackFullNameFromCache(const VmImageRawInfo& vmImg,
                                   QHash<QString, QString>& backFullNamesCache){
    QString fileName = QFileInfo(vmImg.imageFullName).fileName();
    return backFullNamesCache.value(fileName);
}

QString VmDataCollector::getBackFullNameFromQemuImgChain(const QByteArray&
                                                                    qemuImgOut){
    QString backingFile = "-1";

    if (qemuImgOut.isEmpty()){
        return QString();
    }

    QJsonParseError error;
    QJsonDocument doc = QJsonDocument::fromJson(qemuImgOut, &error);

    if (error.error != QJsonParseError::NoError){
        qDebug() << "[EE] JSON parse error:" << error.errorString();
        return QString();
    }

    if (!doc.isArray()){
        qDebug() << "[EE] QEMU output error. Expected JSON array";
        return QString();
    }

    QJsonArray backingChainAray = doc.array();
    QJsonObject imgInfo = backingChainAray.first().toObject();
    backingFile = imgInfo["full-backing-filename"].toString();

    if (backingFile.isEmpty()){
        backingFile = "-1";
    }

    return backingFile;
}

QString VmDataCollector::getBackFullNameFast(const QString& imageFullName){
    QString imageBasePath = QFileInfo(imageFullName).absolutePath();
    QString backFullName;

    for (int i = 0; i < m_vmImagesRawInfo.size(); ++i ){
        // Проверка совпадения по каталогу
        if ( imageBasePath == m_vmImagesRawInfo[i].imageBasePath ){
            // Совпадение imageFullName's, фиксация результата и выход из цикла
            if (m_vmImagesRawInfo[i].imageFullName == imageFullName){
                backFullName = m_vmImagesRawInfo[i].backFullName;
                break;
            }
        }
    }

    return backFullName;
}

//  Образы жёсткого диска из одной цепочки должны лежать в одном каталоге.
QString VmDataCollector::getRootFullName(const QString& imageFullName){
    QString rootFullName = imageFullName;
    QString preImageFullName = imageFullName;
    QString backFullName;

    backFullName = getBackFullNameFast(imageFullName);

    while ( backFullName != "-1" ) {
        preImageFullName = backFullName;
        backFullName = getBackFullNameFast(preImageFullName);

        if (backFullName == ""){
            break;
        }

        rootFullName = preImageFullName;
        preImageFullName = backFullName;
    } ;

    return rootFullName;
}

QString VmDataCollector::getRootVirtSize(const QString& imageFullName){
    QString res;

    QProcess process;
    QEventLoop loop;

    QObject::connect(&process, &QProcess::finished,
        [&](){
            QString output = process.readAllStandardOutput();
            QStringList outputLines = output.split('\n',Qt::SkipEmptyParts);

            // third line is "virtual size: 20 GiB (21474836480 bytes)"
            if (outputLines.size() > 4){
                QStringList parts = outputLines[2].split(" ");
                res = parts[2] + " " + parts[3];
            }
            else {
                output = process.readAllStandardError();
                if (output.contains("Permission denied")){
                    // *** Ситуация, когда к виртуальной машине подключен *** //
                    //     диск с правами -rw-------, прав на чтение данных   //
                    //     через qemu-img info <imageFullName> нет. Далее     //
                    //     попытка получить данные через virsh vol-info ...   //
                    // ****************************************************** //

                    QStringList poolList = this->getPoolList();

                    // *** Файл может быть незарегистрирован в пуле, что *** //
                    // приведёт к ошибке получения информации о нём, поэтому //
                    // пусть virsh перед обращением к файлу обновит пул.     //
                    // ***************************************************** //
                    refreshStoragePools(poolList);

                    res = getVirtSize(imageFullName, poolList);
                }
                else {
                    res = "??? GiB";
                }
            }

            loop.quit();
        });

    process.start("qemu-img", {"info", "--force-share", imageFullName});
    loop.exec();

    return res;
}

QStringList VmDataCollector::getPoolList(){
    QStringList res;

    QProcess process;
    QEventLoop loop;

    QObject::connect(&process, &QProcess::finished,
        [&](){
            QString output = process.readAllStandardOutput();
            QStringList outputLines = output.split('\n',Qt::SkipEmptyParts);
            for (int i = 0; i < outputLines.size(); ++i){
                res.push_back(outputLines[i]);
            }
            loop.quit();
            });

    process.start("virsh", {"--connect=" + m_libVirtConnectURI,
                                               "pool-list", "--all", "--name"});
    loop.exec();

    return res;
}

void VmDataCollector::refreshStoragePools(const QStringList& pools){
    for (int i = 0; i < pools.size(); ++i){
        QProcess process;
        QEventLoop loop;
        QObject::connect(&process, &QProcess::finished,
                                                      &loop, &QEventLoop::quit);
        process.start("virsh",
                {"--connect=" + m_libVirtConnectURI, "pool-refresh", pools[i]});
        loop.exec();
    }
}

QString VmDataCollector::getVirtSize(const QString& imageFullName,
                                                   const QStringList& poolList){
    QString res = "--- GiB";

    for (int i = 0; i < poolList.size(); ++i){
        QProcessEnvironment env;
        env.insert("LANG", "C.UTF-8");

        QProcess process;
        process.setProcessEnvironment(env);
        QEventLoop loop;

        QObject::connect(&process, &QProcess::finished,
            [&](){
                QString output = process.readAllStandardOutput();
                QStringList outputLines = output.split('\n',Qt::SkipEmptyParts);
                for (int i = 0; i < outputLines.size(); ++i){
                    if (outputLines[i].contains("Capacity")){
                        // *** Округление размера до целого числа *** //
                        QString noRoundRes = outputLines[i]
                               .split(':', Qt::SkipEmptyParts).last().trimmed();
                        QStringList resList = noRoundRes.split(' ');
                        int valueRes = qRound(resList.first().toFloat());
                        res = QString::number(valueRes) + " " + resList.last();
                    }
                }
                loop.quit();
                });

        process.start("virsh", {"--connect=" + m_libVirtConnectURI, "vol-info",
                                         "--pool", poolList[i], imageFullName});
        loop.exec();
    }

    return res;
}

QString VmDataCollector::getNodeName(const QString& imageFullName){

    // Получаем SHA256 хеш от строки (минимизация коллизий в именах)
    QByteArray hash;
    hash = QCryptographicHash::hash(imageFullName.toUtf8(),
                                                    QCryptographicHash::Sha256);

    // Берём первые 4 байта (можно больше, но 4 достаточно для uint)
    quint32 hashValue;
    hashValue = qFromBigEndian<quint32>
                            (reinterpret_cast<const uchar *>(hash.constData()));

    // Получаем индекс по модулю размера списка
    int index = hashValue % nodeNameList.size();

    return nodeNameList[index];
}

QString VmDataCollector::getNodeUuid(const QString& fName, bool isRoot){
    // *** Чтобы UUID узла не зависел от конкретного имени файла *** //
    // UUID будет рассчитываться на базе id из файла "0123456789",   //
    // У корневых файлов id нет, там за основу будет взят uuid       //
    // виртуальной машины.                                           //
    // ************************************************************* //
    QString baseData = "baseDataExapmle";

    if (isRoot){
        baseData = m_vm.uuid;
    }
    else {
        static const QRegularExpression re(R"(-id-(\d{10}))");
        QRegularExpressionMatch match = re.match(fName);

        if (match.hasMatch()){
            baseData = match.captured(1);
        }
        else {
            // *** Корректное определение текущего id при создании *** //
            //           первого снапшота от корневого файла.          //
            // ******************************************************* //
            baseData = m_vm.uuid;
        }
    }

    QUuid uuid = QUuid::createUuidV5(QUuid::fromString(QStringLiteral(
                                    "{12329e42-d24e-4ad0-84dd-9e03b8b33e79}")),
                                                                      baseData);
    return uuid.toString(QUuid::WithoutBraces);
}

QString VmDataCollector::getNextBlockDevice(const QString& vmName,
                                                        const QString& busType){
    QString newBlockDevice;

    QEventLoop loop;
    QProcess process;

    QObject::connect(&process, &QProcess::finished,
        [&](int, QProcess::ExitStatus){
            QString output = process.readAllStandardOutput();
            QStringList outputLines = output.split('\n',Qt::SkipEmptyParts);

            QStringList allBlockDev;
            for (int i = 2; i < outputLines.size(); ++i){
                QString line = outputLines[i].trimmed();
                QStringList parts = line.split(" ");
                allBlockDev.push_back(parts.first());
            }

            QString devPrefix;
            if (busType.toLower() == "virtio"){
                devPrefix = "vd";
            }
            else {
                devPrefix = "sd";
            }

            QVector<int> busyLetterIds;
            for (int i = 0; i < allBlockDev.size(); ++i){
                QString blkDev = allBlockDev[i];
                if (blkDev.startsWith(devPrefix)){
                    int blkLetterIndex = blkDev[2].toLower().toLatin1() - 'a';
                    busyLetterIds.push_back(blkLetterIndex);
                }
            }

            int maxBusyLetterIndex = -1;
            if (busyLetterIds.size() < 26){
                for (int i = 0; i < busyLetterIds.size(); ++i){
                    if (busyLetterIds[i] > maxBusyLetterIndex) {
                        maxBusyLetterIndex = busyLetterIds[i];
                    }
                }
            }
            else {
                qDebug() << "[II] No free block devices";
                newBlockDevice = "";
                loop.quit();
            }

            int newLetterIndex = maxBusyLetterIndex + 1;
            QChar newLetter = QChar('a' + newLetterIndex);
            newBlockDevice = devPrefix + newLetter;
            loop.quit();
        });

    process.start("virsh", {"--connect=" + m_libVirtConnectURI,
                                                         "domblklist", vmName});
    loop.exec();
    return newBlockDevice;
}

int VmDataCollector::getFileNameId(const QString& imgFileName){
    int id = -1;

    static const QRegularExpression re(R"(-id-(\d{10}))");
    QRegularExpressionMatch match = re.match(imgFileName);

    if (match.hasMatch()){
        id = match.captured(1).toInt();
    }

    return id;
}

QString VmDataCollector::getFileFullName(const QString& basePath,
                                         const QString& fileName){
    return basePath + "/" + fileName;
}

bool VmDataCollector::checkExtBackChainFiles(const QVector<VmImageRawInfo>&
                                       imgsRawInfo, const QString& backingFile){
    bool res = true;
    QString bName = backingFile;

    while (bName != "-1"){
        bool backingFileFlag = false;
        for (int i = 0; i < imgsRawInfo.size(); ++i){
            if (bName == imgsRawInfo[i].imageFullName){
                bName = imgsRawInfo[i].backFullName;
                backingFileFlag = true;
                break;
            }
        }

        if (!backingFileFlag){
            res = false;
            emit errorMsg("File access error",
                     "Please check your access to the backing file:\n"
                        + QString(" - File name: ") + QFileInfo(bName)
                                                                .fileName()+"\n"
                        + QString(" - Base path: ") + QFileInfo(bName)
                                                               .absolutePath());
            break;
        }
    }

    return res;
}

bool VmDataCollector::checkBackingFile(const QVector<VmImageRawInfo>&
                                       imgsRawInfo, const QString& backingFile){
    bool res = true;
    // *** Родителя не существует, возвращение корректной проверки *** //
    if (backingFile == "-1"){
        return true;
    }

    bool backingFileFlag = false;
    for (int i = 0; i < imgsRawInfo.size(); ++i){
        if (backingFile == imgsRawInfo[i].imageFullName){
            backingFileFlag = true;
            break;
        }
    }

    if (!backingFileFlag){
        res = false;
        emit errorMsg("File access error",
               "Please check your access to the backing file:\n"
                        + QString(" - File name: ") + QFileInfo(backingFile)
                                                                .fileName()+"\n"
                        + QString(" - Base path: ") + QFileInfo(backingFile)
                                                               .absolutePath());
    }

    return res;
}

QSet<int> VmDataCollector::getIdSet(const QVector<VmImageRawInfo>& imgsRawInfo){
    QSet<int> idSet;

    for (int i = 0; i < imgsRawInfo.size(); ++i){
        QString imageFullName = imgsRawInfo[i].imageFullName;
        idSet.insert(getFileNameId(imageFullName));
    }

    return idSet;
}

bool VmDataCollector::checkNodeFilesCount(
                                const QVector<VmImageRawInfo>& imgsRawInfo,
                                const QStringList& mountStorages){

    // ****************************** Теория ******************************  //
    // > Тезис. Для корректного построения цепочек сохранения, требуется     //
    //   наличие всех файлов, соответствующих используемым хранилищам.       //
    //                                                                       //
    // > Объяснение. Если какого-то файла нет, то цепочка сохранений для     //
    //   текущего хранилища обрывается, появляется рассинхронизация.         //
    //                                                                       //
    // > Решение. Определять отсутствущий файл и при обнаружении отсутствия  //
    //   не строить цепочку сохранений с выводом информации о проблеме.      //
    //                                                                       //
    // > Реализация. У всех файлов снапшотов, кроме корневых есть id. Для    //
    //   таких файлов можно создать множество уникальных id и проверять      //
    //   число файлов с таким id, оно должно быть равно количеству хранилищ. //
    //   Для корневых файлов можно определить число файлов без id, оно       //
    //   после предыдущей очистки, тоже должно быть равно числу хранилищ ВМ. //
    // ********************************************************************  //

    bool res = true;

    // *** Формирование списка уникальных идентификаторов *** //
    QSet<int> idSet = getIdSet(imgsRawInfo);

    // *** Число файлов imageFullName c каждым id должно быть равно *** //
    // числу примонтированных дисков mountStorage.size(), если файлов   //
    // меньше, значит есть недоступные файлы из точки сохранения.       //
    // **************************************************************** //
    for (QSet<int>::const_iterator it = idSet.begin(); it != idSet.end(); ++it){
        int id  = *it;
        int counter  = 0;
        // *** Перебор по найденным файлам сохранений  *** //
        for (int j = 0; j < imgsRawInfo.size(); ++j){
            // *** Если файл - корень цепочки, то не важно, *** //
            //     какой у него в названии id.                  //
            if (imgsRawInfo[j].backFullName != "-1"){
                if (id == getFileNameId(imgsRawInfo[j].imageFullName)){
                    counter++;
                }
            }
        }

        if (counter > 0 && counter < mountStorages.size()){
            QVector<VmImageRawInfo> exImagesRawInfo;
            // *** Формирование ветора существующих|доступных файлов *** //
            for (int j = 0; j < imgsRawInfo.size(); ++j){
                if (imgsRawInfo[j].backFullName != "-1"){
                    if (id == getFileNameId(imgsRawInfo[j].imageFullName)){
                        exImagesRawInfo.push_back(imgsRawInfo[j]);
                    }
                }
            }

            QStringList locMountStorages = mountStorages;
            for (int j = locMountStorages.size() - 1; j >= 0; --j){
                // *** При равенстве паттернов названий, идёт удаление из *** //
                // списка примонтированных дисков.                            //
                // То, что останетя и будет недостающим звеном, очевидно.     //
                // ********************************************************** //
                for (int i = 0; i < exImagesRawInfo.size(); ++i){
                    QString imgFName = exImagesRawInfo[i].imageFullName;
                    if (isEqualFileNamePattern(imgFName, locMountStorages[j])){
                        // *** Если файлы расположены в разных каталогах, *** //
                        // то они могут иметь одинаковые имена, поэтому далее //
                        // дополнительная проверка на совпадение пути к файлу.//
                        // ************************************************** //
                        if (isEqualAbsolutePath(imgFName, locMountStorages[j])){
                            locMountStorages.removeAt(j);
                            break;;
                        }
                    }
                }
            }

            // *** В предупреждении достаточно сообщения об одном файле *** //
            QString lostFile = locMountStorages.first();
            lostFile.remove(QRegularExpression("-id-\\d{10}"));
            if (lostFile.endsWith(".qcow2", Qt::CaseInsensitive)){
                    lostFile.chop(QString(".qcow2").size());
            }
            lostFile = lostFile + "-id-" + QString::number(id) + ".qcow2";

            emit errorMsg("File access error",
                     "Please check your access to the workpoint file:\n"
                        + QString(" - File name: ") + QFileInfo(lostFile)
                                                                .fileName()+"\n"
                        + QString(" - Base path: ") + QFileInfo(lostFile)
                                                               .absolutePath());
            res = false;
        }

    }

    return res;
}

bool VmDataCollector::checkImageExistsAndReadble(const QString& fileFullName){
    bool isOk = false;

    QFileInfo fileInfo(fileFullName);
    if (fileInfo.exists() && fileInfo.isFile() && fileInfo.isReadable()){
        isOk = true;
    }
    else {
        // *** Возможна ситуация, когда к виртуальной машине подключен *** //
        //     диск с правами -rw-------, прав на чтение данных через      //
        //     qemu-img info <imageFullName> нет, чтения от данной         //
        //     программы тоже нет, но в ВМ может быть успешно запущена,    //
        //     поэтому пробуем перепроверить доступность файла через       //
        //     virsh vol-info ... Из ограничений - файл должен лежать      //
        //     в одном из томов (pool), а не в произвольном месте диска    //
        // *************************************************************** //

        QStringList poolList = this->getPoolList();

        // *** Файл может быть незарегистрирован в пуле, что *** //
        // приведёт к ошибке получения информации о нём, поэтому //
        // пусть virsh перед обращением к файлу обновит пул.     //
        // ***************************************************** //
        refreshStoragePools(poolList);

        isOk = checkImageExistsAndReadbleByVirsh(fileFullName);
    }
    return isOk;
}

bool VmDataCollector::checkImageExistsAndReadbleByVirsh(const QString&
                                                                  fileFullName){
    bool isOk = false;

    QProcessEnvironment env;
    env.insert("LANG", "C.UTF-8");
    QProcess process;
    process.setProcessEnvironment(env);

    QEventLoop loop;
    QObject::connect(&process, &QProcess::finished, [&](){

            QString output = process.readAllStandardOutput();
            if (!output.contains("error:")) {
                isOk = true;
            }
            loop.quit();
        });

    process.start("virsh", {"--connect=" + m_libVirtConnectURI,
                                                     "vol-info", fileFullName});
    loop.exec();

    return isOk;
}

void VmDataCollector::process(){
    // До getVmFullInfo() в m_vm хранится "скелет" ВМ (name, state, uuid)
    // result - полная версия ВМ с цепочками сохранения и используемыми дискми
    VMachine result;
    result = getVmFullInfo(m_vm);
    emit finished(result);
}

VMachine VmDataCollector::getVmFullInfo(){
    return getVmFullInfo(m_vm);
}

void VmDataCollector::vmListStartTimer(){
    m_getListTimer->start();
}

void VmDataCollector::vmListStopTimer(){
    m_getListTimer->stop();
}

void VmDataCollector::vmListSender(){
    bool isOkVmList = true;
    QVector<VMachine> vmList = getVmList(&isOkVmList);
    // Если в двух запросах uuid & name число VM разное,
    // то результат отбрасывается т.к., данные не консистентны
    if (isOkVmList){
        emit vmListReady(vmList);
    }
}

void VmDataCollector::vmGeneralInfoStartTimer(const VMachine& vm){
    m_vm.uuid = vm.uuid;
    m_getActualVmGeneralInfoTimer->start();
}

void VmDataCollector::vmGeneralInfoStartTimer(){
    m_getActualVmGeneralInfoTimer->start();
}

void VmDataCollector::vmGeneralInfoStopTimer(){
    m_getActualVmGeneralInfoTimer->stop();
}

void VmDataCollector::selectedVmActualInfoSender(){
    bool isOkLoadShortInfo = false;
    VMachine vm = getVmShortInfo(m_vm.uuid, &isOkLoadShortInfo);
    emit newVmInfoReady(vm);
}

void VmDataCollector::getSnapshotXmlInfo(ChainNode& node){
    // Virtual machine information in XML
    QDomDocument vmXmlDoc = getVmXml(m_vm.uuid);
    QDomElement vmXml = vmXmlDoc.documentElement();

    QDomElement snapInfo = vmXml.firstChildElement("metadata")
                        .firstChildElement("libvirt-snapshot-manager:snapInfo");
    QDomNodeList snapshots = snapInfo.elementsByTagName("snapshot");

    // *** Поиск элемента с атрибутом uuid равным node.uuid *** //
    QDomElement snapshotByUuid;
    for (int i = 0; i < snapshots.size(); ++i) {
        QDomElement xmlElement = snapshots.item(i).toElement();
        if (!xmlElement.isNull() && xmlElement.hasAttribute("uuid")) {
            if (xmlElement.attribute("uuid") == node.uuid) {
                snapshotByUuid = xmlElement;
                break;
            }
        }
    }

    node.title = snapshotByUuid.firstChildElement("title").text();
    node.description = snapshotByUuid.firstChildElement("description").text();
}

void VmDataCollector::writeVmTitle(const QString& vm_uuid,
                                                     const QString& newVmTitle){
    QDomDocument vmXmlDoc = getVmXml(vm_uuid);
    QDomElement  vmXml = vmXmlDoc.documentElement();
    QDomElement titleVmXml = vmXml.firstChildElement("title");

    // *** Случай,  когда поле Title не существовало *** //
    if (titleVmXml.isNull()) {
        QDomElement newTitleVmXml = vmXmlDoc.createElement("title");
        QDomText    newTitleVmXmlText = vmXmlDoc.createTextNode(newVmTitle);
        newTitleVmXml.appendChild(newTitleVmXmlText);
        vmXml.appendChild(newTitleVmXml);
    }
    else{
        // Справочно. titleVmXml — это элемент <title>. У элемента
        // есть дочерний текстовый узел (QDomText), в котором
        // реально хранится строка. setNodeValue() для элемента
        // (QDomElement) ничего не меняет, потому что значение
        // текста хранится в его child-узле, а не в самом элементе.
        titleVmXml.firstChild().setNodeValue(newVmTitle);
    }

    pushVmXml(vmXmlDoc);

}

void VmDataCollector::writeVmDescription(const QString& vm_uuid,
                                               const QString& newVmDescription){
    QDomDocument vmXmlDoc = getVmXml(vm_uuid);
    QDomElement  vmXml = vmXmlDoc.documentElement();
    QDomElement descriptionVmXml = vmXml.firstChildElement("description");

    // *** Случай,  когда поле Title не существовало *** //
    if (descriptionVmXml.isNull()) {
        QDomElement newDescriptionVmXml = vmXmlDoc.createElement("description");
        QDomText    newDescriptionVmXmlText = vmXmlDoc
                                              .createTextNode(newVmDescription);
        newDescriptionVmXml.appendChild(newDescriptionVmXmlText);
        vmXml.appendChild(newDescriptionVmXml);
    }
    else{
        // Справочно. titleVmXml — это элемент <title>. У элемента
        // есть дочерний текстовый узел (QDomText), в котором
        // реально хранится строка. setNodeValue() для элемента
        // (QDomElement) ничего не меняет, потому что значение
        // текста хранится в его child-узле, а не в самом элементе.
        descriptionVmXml.firstChild().setNodeValue(newVmDescription);
    }

    pushVmXml(vmXmlDoc);
}

void VmDataCollector::writeSnapTitle(const QStringList& uuid,
                                                   const QStringList& snapInfo){
    QString vm_uuid = uuid[0];
    QString snap_uuid = uuid[1];
    QString snapName = snapInfo[0];
    QString snapTitle = snapInfo[1];

    QDomDocument vmXmlDoc = getVmXml(vm_uuid);

    QDomElement  vmXml = vmXmlDoc.documentElement();

    QDomElement metadataXml = findOrCreateElement(vmXmlDoc, vmXml, "metadata");

    QDomElement snapInfoXml = findOrCreateElement(vmXmlDoc, metadataXml,
                                           "libvirt-snapshot-manager:snapInfo");

    snapInfoXml.setAttribute("xmlns:libvirt-snapshot-manager",
                      "https://github.com/Jurik-Phys/libvirt-snapshot-manager");

    QDomElement snapshotXml = findOrCreateSnapshotElement(vmXmlDoc, snapInfoXml,
                                                                     snap_uuid);
    QDomElement snapNameXml = findOrCreateElement(vmXmlDoc, snapshotXml,
                                                                        "name");
    QDomElement snapTitleXml = findOrCreateElement(vmXmlDoc, snapshotXml,
                                                                       "title");

    writeQDomElementText(vmXmlDoc, snapNameXml, snapName );
    writeQDomElementText(vmXmlDoc, snapTitleXml, snapTitle );

    pushVmXml(vmXmlDoc);
}

void VmDataCollector::writeSnapDescription(const QStringList& uuid,
                                                   const QStringList& snapInfo){
    QString vm_uuid = uuid[0];
    QString snap_uuid = uuid[1];
    QString snapName = snapInfo[0];
    QString snapDescription = snapInfo[1];

    QDomDocument vmXmlDoc = getVmXml(vm_uuid);

    QDomElement  vmXml = vmXmlDoc.documentElement();

    QDomElement metadataXml = findOrCreateElement(vmXmlDoc, vmXml, "metadata");

    QDomElement snapInfoXml = findOrCreateElement(vmXmlDoc, metadataXml,
                                           "libvirt-snapshot-manager:snapInfo");

    snapInfoXml.setAttribute("xmlns:libvirt-snapshot-manager",
                      "https://github.com/Jurik-Phys/libvirt-snapshot-manager");

    QDomElement snapshotXml = findOrCreateSnapshotElement(vmXmlDoc, snapInfoXml,
                                                                     snap_uuid);
    QDomElement snapNameXml = findOrCreateElement(vmXmlDoc, snapshotXml,
                                                                        "name");
    QDomElement snapDescriptionXml = findOrCreateElement(vmXmlDoc, snapshotXml,
                                                                 "description");

    writeQDomElementText(vmXmlDoc, snapNameXml, snapName );
    writeQDomElementText(vmXmlDoc, snapDescriptionXml, snapDescription );

    pushVmXml(vmXmlDoc);
}

void VmDataCollector::rmSnapshotXmlElement(const QStringList& uuid){

    QString vmUuid = uuid[0];
    QString snapUuid = uuid[1];

    QDomDocument vmXmlDoc = getVmXml(vmUuid);

    QDomElement  vmXml = vmXmlDoc.documentElement();

    QDomElement metadataXml = vmXml.firstChildElement("metadata");

    // *** Нет элемента metadata, значит нет и всех остальных элементов *** //
    if (metadataXml.isNull()){
        return;
    }

    QDomElement snapInfoXml = metadataXml
                        .firstChildElement("libvirt-snapshot-manager:snapInfo");

    // *** Нет раздела со снапшотами, удалять нечего *** //
    if (snapInfoXml.isNull()){
        return;
    }

    QDomElement toRemoveSnapshot;
    QDomNodeList snapshots = snapInfoXml.elementsByTagName("snapshot");
    for (int i = 0; i < snapshots.size(); ++i){
        QDomElement tmpSnap = snapshots.at(i).toElement();
        if (!tmpSnap.isNull() && tmpSnap.attribute("uuid") == snapUuid){
            toRemoveSnapshot = tmpSnap;
        }
    }

    if (toRemoveSnapshot.isNull()){
        return;
    }
    else {
        // *** Удаление единственного снапошота *** //
        if (snapshots.size() == 1){
            metadataXml.removeChild(snapInfoXml);
        }
        else {
            snapInfoXml.removeChild(toRemoveSnapshot);
        }
    }

    pushVmXml(vmXmlDoc);
}

void VmDataCollector::pushVmXml(const QDomDocument& vmXmlDoc){
    QEventLoop loop;
    QProcess process;

    QDomElement vmXml = vmXmlDoc.documentElement();
    QString vm_uuid = vmXml.firstChildElement("uuid").text();

    // *** Сохранение временного xml файла *** //
    QString fileName = "/tmp/" + vm_uuid + ".xml";
    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text
                | QIODevice::Truncate)){
        qDebug() << "[EE] Failed to write back XML file.";
        return;
    }

    // *** "4" пробела для отступа при сериализации XML *** //
    QTextStream out(&file);
    vmXmlDoc.save(out, 4);
    file.close();

    QObject::connect(&process, &QProcess::finished,
        [&](){
           // *** Удаление временного xml файла *** //
           if (QFile::exists(fileName)) {
               if (!QFile::remove(fileName)) {
                   qDebug() << "[EE] don't delete:" << fileName;
               }
           }
           loop.quit();
        });

    process.start("virsh", {"--connect=" + m_libVirtConnectURI,
                                                           "define", fileName});
    loop.exec();
}

QDomElement VmDataCollector::findOrCreateElement(QDomDocument& doc,
                                       QDomElement& parent, const QString& tag){
    QDomElement res = parent.firstChildElement(tag);
    if (res.isNull()){
        res = doc.createElement(tag);
        parent.appendChild(res);
    }
    return res;
}

QDomElement VmDataCollector::findOrCreateSnapshotElement(QDomDocument& doc,
                                QDomElement& snapInf, const QString& snap_uuid){
    QDomElement res;

    QDomNodeList snapshots = snapInf.elementsByTagName("snapshot");
    for (int i = 0; i < snapshots.size(); ++i){
        QDomElement tmpSnap = snapshots.at(i).toElement();
        if (!tmpSnap.isNull() && tmpSnap.attribute("uuid") == snap_uuid){
            res = tmpSnap;
        }
    }

    if (res.isNull()){
        res = doc.createElement("snapshot");
        res.setAttribute("uuid", snap_uuid);
        snapInf.appendChild(res);
    }

    return res;
}

void VmDataCollector::writeQDomElementText(QDomDocument& doc, QDomElement& el,
                                                          const QString& value){
    if (!el.isNull() && el.firstChild().isText()){
        el.firstChild().setNodeValue(value);
    }
    else {
        QDomText text = doc.createTextNode(value);
        el.appendChild(text);
    }
}

QStringList VmDataCollector::getExtMountStorages(
                                const QVector<VmImageRawInfo>& imgsRawInfo,
                                            const QStringList& mountStorages) {
    QStringList res;
    int id = -1;

    for (int i = 0; i < mountStorages.size(); ++i){
        id = getFileNameId(mountStorages[i]);
        if (id != -1){
            // *** Файл с id может быть корнем цепочки сохранения *** //
            // Необходимо проверить, наличие у него родителей, если   //
            // родителей нет, то это действительно корень и сброс     //
            // id, полученного из имени файла, в "-1"                 //
            // ****************************************************** //
            for (int k = 0; k < imgsRawInfo.size(); ++k){
                if (imgsRawInfo[k].imageFullName == mountStorages[i]){
                    QString backFullName = imgsRawInfo[k].backFullName;
                    if (backFullName == "-1"){
                        id = -1;
                    }
                }
            }
            break;
        }
    }

    if (id != -1){
        for (int i = 0; i < mountStorages.size(); ++i){
            if (getFileNameId(mountStorages[i]) == -1){
                res.push_back(mountStorages[i]);
            }
        }
    }

    return res;
}

QString VmDataCollector::getVmMachineType(const QDomElement& vmXml){
    return vmXml.firstChildElement("os")
                                .firstChildElement("type").attribute("machine");
}

QDomDocument VmDataCollector::getDomCapabilitiesXml(const QString& machine){
    QDomDocument vmXmlDoc;

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("LANG", "C.UTF-8");

    QProcess process;
    process.setProcessEnvironment(env);
    QEventLoop loop;

    QObject::connect(&process, &QProcess::finished, [&](){

            QString output = process.readAllStandardOutput();
            if (!vmXmlDoc.setContent(output)) {
                // *** Ошибка парсинга, возврат пустого документа *** //
                vmXmlDoc.clear();
            }
            loop.quit();
        });

    process.start("virsh", {"--connect=" + m_libVirtConnectURI,
                                      "domcapabilities", "--machine", machine});
    loop.exec();

    return vmXmlDoc;
}

QString VmDataCollector::getVmMaxCpu(const QString& machine){
    QDomDocument vmXmlDoc = getDomCapabilitiesXml(machine);
    QDomElement  vmXml = vmXmlDoc.documentElement();
    return vmXml.firstChildElement("vcpu").attribute("max");
}

QString VmDataCollector::getVmCpuTopology(const QDomElement& vmXml){
    QString vmCpuTopo = "vcpu " + vmXml.firstChildElement("vcpu").text() + ": ";

    QDomNamedNodeMap cpuAttribues = vmXml.firstChildElement("cpu")
                                    .firstChildElement("topology").attributes();
    for (int i = 0; i < cpuAttribues.count(); ++i ){
        QDomNode attr = cpuAttribues.item(i);
        QString name = attr.nodeName();
        QString value = attr.nodeValue();
        vmCpuTopo = vmCpuTopo + name + " " + value + "; ";
    }
    vmCpuTopo.chop(2);
    if (cpuAttribues.count() > 0) {
        static const QRegularExpression socketsRe(R"(sockets (\d+))");
        static const QRegularExpression coresRe(R"(cores (\d+))");
        static const QRegularExpression threadsRe(R"(threads (\d+))");
        QRegularExpressionMatch sockets = socketsRe.match(vmCpuTopo);
        QRegularExpressionMatch cores   = coresRe.match(vmCpuTopo);
        QRegularExpressionMatch threads = threadsRe.match(vmCpuTopo);
        vmCpuTopo = sockets.captured() + " · " + cores.captured()
                                                   + " · " + threads.captured();
    }
    else {
        static const QRegularExpression vcpuRe(R"(vcpu (\d+))");
        QRegularExpressionMatch vcpu = vcpuRe.match(vmCpuTopo);
        vmCpuTopo = "sockets " + vcpu.captured(1) + " · cores 1 · threads 1";
    }

    return vmCpuTopo;
}

QString VmDataCollector::getVmCpuModel(const QDomElement& vmXml){
    // *** https://libvirt.org/formatdomain.html#cpu-allocation *** //
    QString mode, model;
    mode = vmXml.firstChildElement("cpu").attribute("mode");

    if ( mode == "host-passthrough" ){
        model = mode;
    }

    if ( mode == "host-model" ){
        model = mode;
    }

    if ( mode == "maximum" ){
        model = mode;
    }

    // *** Если режим процессора, "custom", то необходимо *** //
    //     определить выбранную модель процессора             //
    if ( mode == "custom" ){
        model = vmXml.firstChildElement("cpu")
                                             .firstChildElement("model").text();
    }

    return model;
}

void VmDataCollector::setData(const VMachine& vm){
    m_vm = vm;
}

void VmDataCollector::onRequestVmOsInfoUpdate(){
    m_osInfoProvider->reloadData();
    m_vm.os = m_osInfoProvider->getOsInfoByOsId(m_vm.os.id);
}

void VmDataCollector::onRequestVmOsXmlInfoClear(){
    QDomDocument vmXmlDoc = getVmXml(m_vm.uuid);
    QDomElement  vmXml = vmXmlDoc.documentElement();
    QDomElement metadataXml = vmXml.firstChildElement("metadata");
    if (metadataXml.isNull()){
        return;
    }

    QDomElement libOsInfoXml = metadataXml
                                      .firstChildElement("libosinfo:libosinfo");
    if (libOsInfoXml.isNull()){
        return;
    }
    else {
        metadataXml.removeChild(libOsInfoXml);
    }
    pushVmXml(vmXmlDoc);
}

void VmDataCollector::onRequestVmOsXmlInfoUpdate(const OsInfo& osInfo){
    QString libOsInfoNamespace;
    libOsInfoNamespace = "http://libosinfo.org/xmlns/libvirt/domain/1.0";

    QDomDocument vmXmlDoc = getVmXml(m_vm.uuid);
    QDomElement  vmXml = vmXmlDoc.documentElement();
    QDomElement  metadataXml = findOrCreateElement(vmXmlDoc, vmXml, "metadata");
    QDomElement  libOsInfoXml = findOrCreateElement(vmXmlDoc, metadataXml,
                                                         "libosinfo:libosinfo");
    libOsInfoXml.setAttribute("xmlns:libosinfo", libOsInfoNamespace);
    QDomElement libOsIdXml = findOrCreateElement(vmXmlDoc, libOsInfoXml,
                                                                "libosinfo:os");
    libOsIdXml.setAttribute("id", osInfo.id);
    pushVmXml(vmXmlDoc);
}

void VmDataCollector::onRequestVmRamXmlUpdate(const long int& memoryInKiB){

    QDomDocument vmXmlDoc = getVmXml(m_vm.uuid);
    QDomElement  vmXml = vmXmlDoc.documentElement();
    QDomElement  memoryXml = findOrCreateElement(vmXmlDoc, vmXml, "memory");
    QDomElement  currentMemoryXml = findOrCreateElement(vmXmlDoc, vmXml,
                                                               "currentMemory");
    memoryXml.setAttribute("units", "KiB");
    currentMemoryXml.setAttribute("units", "KiB");

    QString memoryValueString = QString::number(memoryInKiB);
    writeQDomElementText(vmXmlDoc, memoryXml, memoryValueString);
    writeQDomElementText(vmXmlDoc, currentMemoryXml, memoryValueString);

    pushVmXml(vmXmlDoc);
}

void VmDataCollector::onRequestVmCpuInfoXmlUpdate(const uint& sockets,
                                         const uint& cores,
                                         const uint& threads,
                                         const QString vmCpuModel){
    // ***    Запись параметров процессора происходит в двух узлах Xml    *** //
    //  1. Узел "<vcpu>" <vcpu placement="static">N</vcpu>                    //
    //  2.A. Узел "<cpu>" без топологии процессора:                           //
    //       <cpu mode="host-passthrough" check="none" migratable="on"/>      //
    //       Данный вариант для записи в xml файл будет выбран тогда, когда   //
    //       в диалоге установлена топология вида N сокетов, 1 поток, 1 ядро. //
    //  2.B. Узел "<cpu>" c топологией процессора:                            //
    //  <cpu mode="host-passthrough" check="none" migratable="on">            //
    //     <topology sockets="9" dies="1" clusters="1" cores="4" threads="2"/>//
    //  </cpu>                                                                //

    QDomDocument vmXmlDoc = getVmXml(m_vm.uuid);
    QDomElement  vmXml = vmXmlDoc.documentElement();

    // *** Write vcpu node *** //
    QDomElement  vCpuXml = findOrCreateElement(vmXmlDoc, vmXml, "vcpu");
    QString vCpu = QString::number(sockets * cores * threads);
    writeQDomElementText(vmXmlDoc, vCpuXml, vCpu);

    // *** Write cpu node *** //
    QDomElement  cpuXml = findOrCreateElement(vmXmlDoc, vmXml, "cpu");

    if ( vmCpuModel != "maximum" || vmCpuModel != "host-passthrough" ){
        // *** host-passthrough, maximum mode поддерживают migratable *** //
        //     но host-model и тем более custom не применяются, если      //
        //     есть данный атрибут, migratable необходимо удалить         //
        cpuXml.removeAttribute("migratable");
    }

    // *** Все модели разделены на две группы "host" и "custom" *** //
    //     Во втором случае необходимо создавать или обновлять      //
    //     узел "model", у "host" такого узла нет                   //
    QString cpuMode("host");
    if (vmCpuModel == "maximum" || vmCpuModel == "host-passthrough"
                                             || vmCpuModel == "host-model"){
        cpuMode = "host";
    }
    else {
        cpuMode = "custom";
    }

    if ( cpuMode != "custom" ){
        // *** Удаление атрибута match и узла model, *** //
        //     характерных для mode="custom"             //
        cpuXml.removeAttribute("match");
        QDomElement modelXml = cpuXml.firstChildElement("model");
        if (!modelXml.isNull()) {
            cpuXml.removeChild(modelXml);
        }

        if ( vmCpuModel == "host-model" ){
            // *** Для host-model по умолчанию check="partial" *** //
            cpuXml.setAttribute("check", "partial");

            // *** Установка атрибута "mode" *** //
            cpuXml.setAttribute("mode", vmCpuModel);
        }
        else {
            // *** Для host-passthrough, maximum check="none" *** //
            cpuXml.setAttribute("check", "none");

            // *** Установка атрибута "mode" *** //
            cpuXml.setAttribute("mode", vmCpuModel);
        }
    }
    else { // Для "custom" необходимо создавать или обновлять узел "model"
        cpuXml.setAttribute("check", "partial");
        cpuXml.setAttribute("match", "exact");
        cpuXml.setAttribute("mode", cpuMode);

        QDomElement modelXml = cpuXml.firstChildElement("model");
        if (modelXml.isNull()) {
            modelXml = vmXmlDoc.createElement("model");
            modelXml.appendChild(vmXmlDoc.createTextNode(vmCpuModel));
            cpuXml.appendChild(modelXml);
            modelXml.setAttribute("fallback", "allow");
        }
        else {
            writeQDomElementText(vmXmlDoc, modelXml, vmCpuModel);
        }
    }

    // *** Управление узлом "topology" *** //
    if ( cores == 1 && threads == 1 ){ // Узел "topology" не требуется (default)
        QDomElement  topoXml = cpuXml.firstChildElement("topology");
        if (!topoXml.isNull()){
            cpuXml.removeChild(topoXml);
        }
    }
    else { // Создание или обновление узла "topology"
        QDomElement cpuTopoXml = cpuXml.firstChildElement("topology");
        if (cpuTopoXml.isNull()) {
            cpuTopoXml = vmXmlDoc.createElement("topology");
            cpuXml.appendChild(cpuTopoXml);
        }
        cpuTopoXml.setAttribute("sockets", sockets);
        cpuTopoXml.setAttribute("cores", cores);
        cpuTopoXml.setAttribute("threads", threads);
    }

    writeQDomElementText(vmXmlDoc, cpuXml, QString());
    pushVmXml(vmXmlDoc);
}

// End vmDataCollector.cpp
