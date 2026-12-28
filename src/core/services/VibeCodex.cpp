#include "core/services/VibeVision.h"
#include "core/ai/AiCliAdapter.h"
#include <QDeadlineTimer>
#include <QDebug>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <algorithm>

namespace OWzx::VibeVision {
// Vibe requests have no application tools, conversation transcript or project
// access. Keep the ordinary agent CLI command and its tool loop separate.
CodexAnswer codexDesign(const NativeAiAgentRuntime::Config &cfg, const QString &text,
                        const Images &images, const std::shared_ptr<std::atomic_bool> &cancelled,
                        bool maxReasoning, std::chrono::milliseconds timeout, const QByteArray &schema)
{
  const auto isCancelled = [&] { return cancelled && cancelled->load(); };
  if (cfg.protocol != AiApiProtocol::CliCodex || isCancelled()) return {};
  const auto program = aiResolveCliExecutable(cfg.protocol,cfg.baseUrl);
  QTemporaryDir scratch;
  if (!program.ok || !scratch.isValid()) return {};
  const auto result = scratch.filePath("answer.json");
  const bool useMax = maxReasoning && cfg.model == QLatin1String("gpt-6.3-astra");
  QStringList args{"exec","--skip-git-repo-check","--ignore-user-config","--ephemeral",
                   // TMPDIR may be inside a checkout. Skip automatic AGENTS.md
                   // discovery even there, independently of user config loading.
                   "-c","project_doc_max_bytes=0",
                   "--sandbox","read-only","--disable","shell_tool","--disable","unified_exec",
                   "--disable","apps","--disable","multi_agent","-m",cfg.model,
                   "-c",useMax ? "model_reasoning_effort=\"max\"" : "model_reasoning_effort=\"high\"","-o",result};
  if (!schema.isEmpty()) {
    QFile spec(scratch.filePath("response.json"));
    if (!spec.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        spec.write(schema) != schema.size() || !spec.flush())
      return {};
    spec.close();
    args << "--output-schema" << spec.fileName() << "-c" << "web_search=\"disabled\""
         << "-c" << "mcp_servers={}" << "--enable" << "skip_host_skill_discovery";
    for (const auto *feature : {"plugins", "hooks", "multi_agent_v2", "browser_use", "computer_use",
                                "image_generation", "view_image", "memories", "unified_exec_tty",
                                "shell_snapshot", "code_mode", "workspace_dependencies"})
      args << "--disable" << feature;
  }
  auto prompt = cfg.systemPrompt + QStringLiteral("\nReply with the requested JSON only. "
      "Do not run tools, open files or search.\n") + text;
  int i = 0;
  for (const auto &image : images) {
    if (isCancelled()) return {};
    const auto path = scratch.filePath(QStringLiteral("view%1.png").arg(++i));
    const auto png = QByteArray::fromBase64(image.base64Png.toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
    QFile out(path);
    if (png.isEmpty() || !out.open(QIODevice::WriteOnly|QIODevice::NewOnly) ||
        out.write(png) != png.size() || !out.flush()) return {};
    args << "-i" << path;
    prompt += QStringLiteral("\nImage %1: %2").arg(i).arg(image.label);
  }
  args << "-";
  QProcess process;
  process.setWorkingDirectory(scratch.path());
  auto env = aiBuildCliProcessEnvironment(QProcessEnvironment::systemEnvironment());
  // No inherited workspace identity. Authentication stays inside Codex.
  env.remove("PWD");
  env.remove("OLDPWD");
  process.setProcessEnvironment(env);
  process.setStandardOutputFile(QProcess::nullDevice());
  if (isCancelled()) return {};
  process.start(program.program,args);
  if (!process.waitForStarted(5000)) return {};
  process.write(prompt.toUtf8());
  process.closeWriteChannel();
  // Detailed procedural designs can exceed five minutes. Keep Stop responsive
  // throughout the deadline, without automatic resubmission or extra charges.
  QByteArray stderrBuf;
  constexpr qsizetype kMaxStderrBytes = 8 * 1024;
  auto drainStderr = [&] {
    const QByteArray chunk = process.readAllStandardError();
    if (!chunk.isEmpty() && stderrBuf.size() < kMaxStderrBytes)
      stderrBuf.append(chunk.left(kMaxStderrBytes - stderrBuf.size()));
  };
  const QDeadlineTimer deadline(timeout, Qt::PreciseTimer);
  while (process.state() != QProcess::NotRunning) {
    if (isCancelled() || deadline.hasExpired()) {
      process.kill();
      process.waitForFinished();
      return {{}, !isCancelled()};
    }
    process.waitForFinished(int(std::clamp<qint64>(deadline.remainingTime(), 1, 100)));
    drainStderr();
  }
  drainStderr();
  if (isCancelled())
    return {};
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode()) {
    const QString diag = QString::fromUtf8(stderrBuf).trimmed().left(512);
    qWarning().noquote()
        << QStringLiteral("VibeCodex: codex exec failed (exitStatus=%1, exitCode=%2)%3")
               .arg(int(process.exitStatus()))
               .arg(process.exitCode())
               .arg(diag.isEmpty() ? QString() : QStringLiteral(": ") + diag);
    return {};
  }
  QFile answer(result);
  if (!answer.open(QIODevice::ReadOnly) || answer.size() > 512 * 1024) return {};
  return {QString::fromUtf8(answer.readAll()).trimmed(), false};
}
}
