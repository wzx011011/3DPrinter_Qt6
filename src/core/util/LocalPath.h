#pragma once

#include <QString>
#include <QStringList>
#include <QUrl>

namespace OWzx
{

// A sliced toolpath archive is not an editable project.
inline bool isProjectArchivePath(const QString &path)
{
  return path.endsWith(QStringLiteral(".cxprj"), Qt::CaseInsensitive)
      || (path.endsWith(QStringLiteral(".3mf"), Qt::CaseInsensitive)
          && !path.endsWith(QStringLiteral(".gcode.3mf"), Qt::CaseInsensitive));
}

// Local path of what a file / folder dialog hands over.
//
// QML `url` values expose no toLocalFile() (Qt 6), so QML never decodes a
// pick itself: it hands the url to BackendContext::urlToLocalPath, or the
// url's string to a C++ sink that calls this function. Every C++ entry that
// takes a path from QML goes through here.
//
// A file:// URL is decoded with QUrl::toLocalFile(), which keeps CJK,
// spaces, '%' and friends intact on every platform; anything else is a local
// path already and is returned unchanged.
inline QString urlToLocalPath(const QString &pathOrUrl)
{
  const QUrl url(pathOrUrl);
  return url.isLocalFile() ? url.toLocalFile() : pathOrUrl;
}

// Same for an already parsed url; one that is not a file keeps its string.
inline QString urlToLocalPath(const QUrl &url)
{
  return url.isLocalFile() ? url.toLocalFile() : url.toString();
}

// QtQuick's Unix breadcrumb editor may omit the leading slash for a pick
// rooted at /. Do not prepend it to drive letters, UNC paths or file URLs.
inline QString dialogOutputPath(const QString &pick)
{
  const QString path = urlToLocalPath(pick);
#ifdef Q_OS_UNIX
  if (!path.isEmpty() && !path.startsWith('/') && QUrl(pick).scheme().isEmpty())
    return QStringLiteral("/") + path;
#endif
  return path;
}

// Every entry of a multi-file pick.
inline QStringList urlsToLocalPaths(const QStringList &pathsOrUrls)
{
  QStringList paths;
  paths.reserve(pathsOrUrls.size());
  for (const QString &entry : pathsOrUrls)
    paths.append(urlToLocalPath(entry));
  return paths;
}

} // namespace OWzx
