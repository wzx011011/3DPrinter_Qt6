// AiMessageDecorate implementation — see AiMessageDecorate.h.

#include "AiMessageDecorate.h"

#include "core/ai/AiToolPolicy.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>

namespace OWzx::AiMessageDecorate {

QString prettyToolName(const QString &name) {
  const QString prefix = QStringLiteral("mcp__owzx__");
  return name.startsWith(prefix) ? name.mid(prefix.size()) : name;
}

bool isReadOnlyTool(const QString &name) {
  return AiToolPolicy::isQuery(name);
}

QString toolLabel(const QString &name) {
  static const QHash<QString, const char *> actions = {
      {QStringLiteral("open_vibe_editor"), "Vibe 3D"},
      {QStringLiteral("cad_get_parametric_info"), QT_TRANSLATE_NOOP("AiMessageDecorate", "查看参数化信息")},
      {QStringLiteral("cad_update_params"), QT_TRANSLATE_NOOP("AiMessageDecorate", "更新建模参数")},
      {QStringLiteral("cad_build_parametric"), QT_TRANSLATE_NOOP("AiMessageDecorate", "参数化建模")},
      {QStringLiteral("new_project"), QT_TRANSLATE_NOOP("AiMessageDecorate", "新建工程")},
      {QStringLiteral("open_project"), QT_TRANSLATE_NOOP("AiMessageDecorate", "打开工程")},
      {QStringLiteral("export_model"), QT_TRANSLATE_NOOP("AiMessageDecorate", "导出模型")},
      {QStringLiteral("export_objects_stl"), QT_TRANSLATE_NOOP("AiMessageDecorate", "导出对象")},
      {QStringLiteral("delete_plate"), QT_TRANSLATE_NOOP("AiMessageDecorate", "删除打印板")},
      {QStringLiteral("save_preset"), QT_TRANSLATE_NOOP("AiMessageDecorate", "保存预设")},
      {QStringLiteral("delete_preset"), QT_TRANSLATE_NOOP("AiMessageDecorate", "删除预设")},
      {QStringLiteral("send_print"), QT_TRANSLATE_NOOP("AiMessageDecorate", "发送打印")},
      {QStringLiteral("print_control"), QT_TRANSLATE_NOOP("AiMessageDecorate", "控制打印任务")},
      {QStringLiteral("device_lan_control"), QT_TRANSLATE_NOOP("AiMessageDecorate", "控制局域网打印机")},
      {QStringLiteral("print_device_file"), QT_TRANSLATE_NOOP("AiMessageDecorate", "打印设备文件")},
      {QStringLiteral("delete_device_file"), QT_TRANSLATE_NOOP("AiMessageDecorate", "删除设备文件")},
      {QStringLiteral("delete_calibration_entry"), QT_TRANSLATE_NOOP("AiMessageDecorate", "删除校准记录")},
      {QStringLiteral("reset_calibration_params"), QT_TRANSLATE_NOOP("AiMessageDecorate", "重置校准参数")},
      {QStringLiteral("save_calibration_to_preset"), QT_TRANSLATE_NOOP("AiMessageDecorate", "保存校准结果到预设")},
      {QStringLiteral("reset_preferences"), QT_TRANSLATE_NOOP("AiMessageDecorate", "重置助手可修改的偏好设置")},
      {QStringLiteral("cloud_logout"), QT_TRANSLATE_NOOP("AiMessageDecorate", "退出云端账号")},
      {QStringLiteral("unbind_cloud_device"), QT_TRANSLATE_NOOP("AiMessageDecorate", "解绑云端设备")},
      {QStringLiteral("get_preference"), QT_TRANSLATE_NOOP("AiMessageDecorate", "读取偏好设置")},
      {QStringLiteral("set_preference"), QT_TRANSLATE_NOOP("AiMessageDecorate", "修改偏好设置")},
  };
  if (const auto *label = actions.value(name))
    return QCoreApplication::translate("AiMessageDecorate", label);
  static const QHash<QString, QString> kLabels = {
      {QStringLiteral("get_app_state"), QStringLiteral("查看应用状态")},
      {QStringLiteral("get_scene"), QStringLiteral("查看场景对象")},
      {QStringLiteral("get_plate_info"), QStringLiteral("查看板信息")},
      {QStringLiteral("get_slice_status"), QStringLiteral("查看切片进度")},
      {QStringLiteral("get_object_info"), QStringLiteral("查看对象详情")},
      {QStringLiteral("list_config_keys"), QStringLiteral("查询可调参数")},
      {QStringLiteral("load_model"), QStringLiteral("导入模型")},
      {QStringLiteral("delete_object"), QStringLiteral("删除对象")},
      {QStringLiteral("duplicate_object"), QStringLiteral("复制对象")},
      {QStringLiteral("set_object_transform"), QStringLiteral("调整变换")},
      {QStringLiteral("arrange_objects"), QStringLiteral("自动排布")},
      {QStringLiteral("orient_objects"), QStringLiteral("自动摆向")},
      {QStringLiteral("set_config_value"), QStringLiteral("修改参数")},
      {QStringLiteral("select_preset"), QStringLiteral("切换预设")},
      {QStringLiteral("slice_plate"), QStringLiteral("切片")},
      {QStringLiteral("slice_all_plates"), QStringLiteral("切片全部板")},
      {QStringLiteral("cancel_slice"), QStringLiteral("取消切片")},
      {QStringLiteral("export_gcode"), QStringLiteral("导出 G-code")},
      {QStringLiteral("switch_page"), QStringLiteral("切换页面")},
      {QStringLiteral("select_object"), QStringLiteral("选中对象")},
      {QStringLiteral("toggle_sidebar"), QStringLiteral("收起/展开侧栏")},
      {QStringLiteral("undo"), QStringLiteral("撤销")},
      {QStringLiteral("redo"), QStringLiteral("重做")},
      {QStringLiteral("save_project"), QStringLiteral("保存项目")},
      {QStringLiteral("clear_project"), QStringLiteral("清空工作区")},
  };
  return kLabels.value(name, name);
}

namespace {

QString pageDisplayName(const QVariantMap &input) {
  const QVariant raw = input.value(QStringLiteral("page"));
  const QString text = raw.toString();
  if (text.compare(QStringLiteral("home"), Qt::CaseInsensitive) == 0)
    return QStringLiteral("首页");
  if (text.compare(QStringLiteral("prepare"), Qt::CaseInsensitive) == 0)
    return QStringLiteral("准备");
  if (text.compare(QStringLiteral("preview"), Qt::CaseInsensitive) == 0)
    return QStringLiteral("预览");
  if (text.compare(QStringLiteral("monitor"), Qt::CaseInsensitive) == 0 ||
      text.compare(QStringLiteral("device"), Qt::CaseInsensitive) == 0)
    return QStringLiteral("设备");
  if (text.compare(QStringLiteral("preferences"), Qt::CaseInsensitive) == 0)
    return QStringLiteral("偏好设置");
  return QStringLiteral("页面 %1").arg(text);
}

}  // namespace

QString toolDetail(const QString &name, const QVariantMap &input) {
  if (name == QLatin1String("open_project") || name == QLatin1String("new_project")
      || name == QLatin1String("save_project") || name == QLatin1String("clear_project")) {
    QStringList lines;
    const auto current = input.value(QStringLiteral("currentProject")).toString();
    const auto path = input.value(QStringLiteral("path")).toString();
    if (!current.isEmpty() && current != path)
      lines << QObject::tr("当前工程：%1").arg(current);
    if (!path.isEmpty())
      lines << QObject::tr("目标文件：%1").arg(path);
    return lines.join(QLatin1Char('\n'));
  }
  if (name == QLatin1String("export_model") || name == QLatin1String("export_objects_stl")) {
    const auto path = input.value(QStringLiteral("path")).toString();
    const auto files = input.value(QStringLiteral("fileNames")).toString();
    const QString scope = input.value(QStringLiteral("selectedOnly")).toBool()
        ? QObject::tr("仅选中对象") : QObject::tr("所有对象");
    if (files.isEmpty())
      return QObject::tr("%1\n目标文件：%2").arg(scope, path);
    return QObject::tr("%1\n目标目录：%2\n按对象名逐个新建，重名时追加序号：%3").arg(scope, path, files);
  }
  if (name == QLatin1String("delete_plate"))
    return QObject::tr("第 %1 块打印板").arg(input.value(QStringLiteral("plateIndex")).toInt() + 1);
  if (input.contains(QStringLiteral("preset")))
    return input.value(QStringLiteral("preset")).toString();
  if (name == QLatin1String("delete_calibration_entry") || name == QLatin1String("unbind_cloud_device"))
    return QObject::tr("第 %1 项").arg(input.value(QStringLiteral("index")).toInt() + 1);
  if (input.contains(QStringLiteral("device"))) {
    QStringList fields;
    for (const auto *key : {"device", "task", "action", "axis", "value", "fileName", "gcodePath"})
      if (input.contains(QLatin1String(key)))
        fields << input.value(QLatin1String(key)).toString();
    return fields.join(QLatin1Char('\n'));
  }
  if (name == QLatin1String("load_model")) {
    const QString path = input.value(QStringLiteral("path")).toString();
    return path.isEmpty() ? QString() : QFileInfo(path).fileName();
  }
  if (name == QLatin1String("delete_object") ||
      name == QLatin1String("duplicate_object") ||
      name == QLatin1String("select_object") ||
      name == QLatin1String("set_object_transform")) {
    const int index = input.value(QStringLiteral("index"), -1).toInt();
    return index >= 0 ? QStringLiteral("第 %1 个对象").arg(index + 1) : QString();
  }
  if (name == QLatin1String("set_config_value")) {
    const QString key = input.value(QStringLiteral("key")).toString();
    if (key.isEmpty())
      return QString();
    return QStringLiteral("%1：%2").arg(
        key, input.value(QStringLiteral("value")).toString());
  }
  if (name == QLatin1String("select_preset") || name == QLatin1String("delete_preset")) {
    const QString name2 = input.value(QStringLiteral("name")).toString();
    return name2.isEmpty() ? QString()
                           : QStringLiteral("%1（%2）").arg(
                                 name2, input.value(QStringLiteral("kind")).toString());
  }
  if (name == QLatin1String("export_gcode")) {
    const QString path = input.value(QStringLiteral("path")).toString();
    return path.isEmpty() ? QString() : QFileInfo(path).fileName();
  }
  if (name == QLatin1String("switch_page"))
    return pageDisplayName(input);
  if (name == QLatin1String("cad_build_parametric")) {
    const QString modelName = input.value(QStringLiteral("name")).toString();
    return modelName.isEmpty() ? QStringLiteral("build123d 脚本") : modelName;
  }
  if (name == QLatin1String("cad_update_params")) {
    const QVariantMap params = input.value(QStringLiteral("params")).toMap();
    if (!params.isEmpty()) {
      QStringList parts;
      for (auto it = params.cbegin(); it != params.cend() && parts.size() < 3; ++it)
        parts.append(QStringLiteral("%1=%2").arg(it.key(), it.value().toString()));
      return parts.join(QStringLiteral(", "));
    }
  }
  return {};
}

QString riskText(const QString &name, const QVariantMap &input) {
  if (name == QLatin1String("reset_preferences"))
    return QObject::tr("仅重置助手可以修改的偏好设置。AI 连接和凭据将保持不变。");
  if (name == QLatin1String("save_project"))
    return QObject::tr("如需替换已有文件，应用将另行确认目标。");
  if (name == QLatin1String("export_model") || name == QLatin1String("export_objects_stl"))
    return QObject::tr("仅新建文件，不会覆盖已有文件。");
  if (name == QLatin1String("open_project") || name == QLatin1String("new_project"))
    return QObject::tr("此操作会替换当前工作区。");
  if (name == QLatin1String("print_control") && input.value(QStringLiteral("action")) == QStringLiteral("stop"))
    return QObject::tr("将停止当前打印任务。");
  if (name == QLatin1String("delete_object")) {
    const int index = input.value(QStringLiteral("index"), -1).toInt();
    return index >= 0
               ? QStringLiteral("将从当前板删除第 %1 个对象，可通过撤销恢复。").arg(index + 1)
               : QStringLiteral("将从当前板删除该对象，可通过撤销恢复。");
  }
  if (name == QLatin1String("clear_project"))
    return QStringLiteral("将移除工作区的所有对象与板，且此操作不可撤销。");
  return {};
}

QString friendlyResult(bool ok, const QString &summary) {
  if (!ok)
    return summary.left(200);
  const QJsonDocument doc = QJsonDocument::fromJson(summary.toUtf8());
  if (!doc.isObject())
    return {};
  const QJsonObject obj = doc.object();
  if (obj.contains(QLatin1String("statusLabel")))
    return obj.value(QLatin1String("statusLabel")).toString();
  if (obj.contains(QLatin1String("appliedValue")))
    return QStringLiteral("已应用：%1 = %2")
        .arg(obj.value(QLatin1String("key")).toString(),
             obj.value(QLatin1String("appliedValue")).toVariant().toString());
  if (obj.contains(QLatin1String("cadId")) && obj.contains(QLatin1String("geometry"))) {
    const QJsonObject geo = obj.value(QStringLiteral("geometry")).toObject();
    const double volCm3 = geo.value(QStringLiteral("volumeCm3")).toDouble();
    const bool wt = geo.value(QStringLiteral("watertight")).toBool();
    return QStringLiteral("体积 %1 cm³ · %2")
        .arg(QString::number(volCm3, 'f', 2),
             wt ? QStringLiteral("水密") : QStringLiteral("需检查"));
  }
  if (obj.contains(QLatin1String("path"))) {
    const QString path = obj.value(QLatin1String("path")).toString();
    if (!path.isEmpty())
      return QFileInfo(path).fileName();
  }
  if (obj.contains(QLatin1String("objectCountAfter")))
    return QStringLiteral("现有 %1 个对象")
        .arg(obj.value(QLatin1String("objectCountAfter")).toInt());
  if (obj.contains(QLatin1String("name")) && obj.contains(QLatin1String("kind")))
    return QStringLiteral("已切换到 %1").arg(obj.value(QLatin1String("name")).toString());
  return {};
}

QVariantMap decorateToolEntry(QVariantMap entry, const QString &rawName,
                              const QJsonObject &input) {
  const QString name = prettyToolName(rawName);
  const QVariantMap inputMap = input.toVariantMap();
  entry.insert(QStringLiteral("toolName"), name);
  entry.insert(QStringLiteral("toolLabel"), toolLabel(name));
  entry.insert(QStringLiteral("toolDetail"), toolDetail(name, inputMap));
  entry.insert(QStringLiteral("riskText"), riskText(name, inputMap));
  entry.insert(QStringLiteral("readOnly"), isReadOnlyTool(name));
  entry.insert(QStringLiteral("toolInput"), inputMap);
  return entry;
}

}  // namespace OWzx::AiMessageDecorate
