/*
    SPDX-FileCopyrightText: 2026 Kristen McWilliam <kristen@kde.org>

    SPDX-License-Identifier: LGPL-2.1-or-later
*/

#ifndef KNSCORE_URLSECURITY_P_H
#define KNSCORE_URLSECURITY_P_H

#include <KLocalizedString>

#include <QHostAddress>
#include <QUrl>

namespace KNSCore
{
/*!
 * Whether data fetched from \a url could be tampered with in transit.
 *
 * Loopback hosts are exempt, to allow for local test servers.
 *
 * \internal
 */
inline bool isInsecureUrl(const QUrl &url)
{
    if (url.scheme() != QLatin1String("http")) {
        return false;
    }
    const QString host = url.host();
    return host != QLatin1String("localhost") && !QHostAddress(host).isLoopback();
}

/*!
 * Returns \a url with HTTP upgraded to HTTPS if isInsecureUrl(), or unchanged otherwise.
 *
 * Downloaded content is not otherwise authenticated, so there must be no fallback to the original URL.
 *
 * \internal
 */
inline QUrl secureUrl(const QUrl &url)
{
    if (!isInsecureUrl(url)) {
        return url;
    }
    QUrl secure = url;
    secure.setScheme(QStringLiteral("https"));
    if (secure.port() == 80) {
        secure.setPort(-1);
    }
    return secure;
}

/*!
 * The user-facing explanation for failing to load provider data from \a url after it was upgraded by secureUrl().
 *
 * \internal
 */
inline QString secureLoadFailedMessage(const QUrl &url)
{
    return i18n("Could not load content from %1 using a secure connection (HTTPS).", url.toDisplayString());
}
}

#endif
