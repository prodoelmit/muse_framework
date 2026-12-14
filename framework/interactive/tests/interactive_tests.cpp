/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-CLA-applies
 *
 * MuseScore Studio
 * Music Composition & Notation
 *
 * Copyright (C) 2026 MuseScore Limited and others
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <gmock/gmock.h>

#include <QCoreApplication>
#include <QPointer>

#include "async/processevents.h"
#include "modularity/ioc.h"
#include "ui/view/widgetdialog.h"

#include "interactive/internal/interactive.h"

#include "mocks/interactiveuriregistermock.h"

using ::testing::_;
using ::testing::NiceMock;
using ::testing::Return;

using namespace muse;
using namespace muse::interactive;

namespace muse::interactive {
//! Remembers the last created instance, so that a test can act on the opened dialog
class TestWidgetDialog : public ui::WidgetDialog
{
public:
    TestWidgetDialog()
    {
        last = this;
    }

    static inline QPointer<ui::WidgetDialog> last;
};

class Interactive_InteractiveTests : public ::testing::Test, public async::Asyncable
{
protected:
    void SetUp() override
    {
        m_uriRegister = std::make_shared<NiceMock<InteractiveUriRegisterMock> >();
        modularity::globalIoc()->unregister<IInteractiveUriRegister>("utests");
        modularity::globalIoc()->registerExport<IInteractiveUriRegister>("utests", m_uriRegister);

        m_interactive = std::make_shared<Interactive>(std::make_shared<modularity::Context>(1));
    }

    void TearDown() override
    {
        delete TestWidgetDialog::last.data();
        m_interactive.reset();
        modularity::globalIoc()->unregister<IInteractiveUriRegister>("utests");
        m_uriRegister.reset();
    }

    //! Nothing is registered, so nothing can be opened
    void givenNothingIsRegistered()
    {
        ON_CALL(*m_uriRegister, meta(_)).WillByDefault(Return(ContainerMeta()));
    }

    void givenWidgetDialogIsRegistered()
    {
        const int typeId = qRegisterMetaType<TestWidgetDialog>("TestWidgetDialog");
        ON_CALL(*m_uriRegister, meta(_)).WillByDefault(Return(ContainerMeta(ContainerMeta::QWidgetDialog, typeId)));
    }

    struct OpenResult {
        int resolvedCount = 0;
        int rejectedCount = 0;
        int rejectCode = 0;
    };

    void openDialog(OpenResult& result)
    {
        m_interactive->open(UriQuery("test://dialog"))
        .onResolve(this, [&result](const Val&) {
            ++result.resolvedCount;
        })
        .onReject(this, [&result](int code, const std::string&) {
            ++result.rejectedCount;
            result.rejectCode = code;
        });
    }

    static void drainDeferredCalls()
    {
        for (int i = 0; i < 10; ++i) {
            async::processMessages();
        }
    }

    std::shared_ptr<InteractiveUriRegisterMock> m_uriRegister;
    std::shared_ptr<IInteractive> m_interactive;
};

TEST_F(Interactive_InteractiveTests, Question_CannotBeOpened_IsAnsweredWithCancel)
{
    //! [GIVEN] The question cannot be opened (its dialog is not registered)
    givenNothingIsRegistered();

    //! [WHEN] Asking...
    bool resolved = false;
    bool rejected = false;
    IInteractive::Result result;

    m_interactive->question("Title", "Text", { IInteractive::Button::Yes, IInteractive::Button::No })
    .onResolve(this, [&resolved, &result](const IInteractive::Result& res) {
        resolved = true;
        result = res;
    })
    .onReject(this, [&rejected](int, const std::string&) {
        rejected = true;
    });

    drainDeferredCalls();

    //! [THEN] ...the answer is Cancel, and the failure is reported, the caller does not wait forever
    EXPECT_TRUE(resolved);
    EXPECT_EQ(result.standardButton(), IInteractive::Button::Cancel);
    EXPECT_TRUE(rejected);
}

TEST_F(Interactive_InteractiveTests, Open_CannotBeOpened_ReportsTheFailure)
{
    //! [GIVEN] The dialog cannot be opened (it is not registered)
    givenNothingIsRegistered();

    //! [WHEN] Opening it...
    bool resolved = false;
    bool rejected = false;

    m_interactive->open(UriQuery("test://a"))
    .onResolve(this, [&resolved](const Val&) {
        resolved = true;
    })
    .onReject(this, [&rejected](int, const std::string&) {
        rejected = true;
    });

    drainDeferredCalls();

    //! [THEN] ...the failure is reported, the caller does not wait forever
    EXPECT_FALSE(resolved);
    EXPECT_TRUE(rejected);
}

TEST_F(Interactive_InteractiveTests, WidgetDialog_ClosedBeforeItIsRegistered_IsFinished)
{
    //! [GIVEN] A widget dialog is shown, but its registration is still deferred
    givenWidgetDialogIsRegistered();

    OpenResult result;
    openDialog(result);
    ASSERT_TRUE(TestWidgetDialog::last);
    ASSERT_TRUE(TestWidgetDialog::last->isVisible());

    //! [WHEN] It is closed before the deferred calls run (e.g. Esc right after show)
    TestWidgetDialog::last->close();
    drainDeferredCalls();

    //! [THEN] No phantom dialog is left, and the caller gets Cancel
    EXPECT_TRUE(m_interactive->stack().empty());
    EXPECT_FALSE(m_interactive->topWindowIsWidget());
    EXPECT_EQ(result.resolvedCount, 0);
    EXPECT_EQ(result.rejectedCount, 1);
    EXPECT_EQ(result.rejectCode, static_cast<int>(Ret::Code::Cancel));
}

TEST_F(Interactive_InteractiveTests, WidgetDialog_ClosedAfterItIsRegistered_IsFinishedOnce)
{
    //! [GIVEN] An opened and registered widget dialog
    givenWidgetDialogIsRegistered();

    int uriChangedCount = 0;
    m_interactive->currentUri().ch.onReceive(this, [&uriChangedCount](const Uri&) {
        ++uriChangedCount;
    });

    OpenResult result;
    openDialog(result);
    drainDeferredCalls();

    ASSERT_TRUE(TestWidgetDialog::last);
    ASSERT_EQ(m_interactive->stack().size(), 1u);
    ASSERT_TRUE(m_interactive->topWindowIsWidget());

    //! [WHEN] Closing it (QDialog reports this both as a close event and as `rejected`)
    TestWidgetDialog::last->close();
    drainDeferredCalls();

    //! [THEN] It is finished exactly once
    EXPECT_TRUE(m_interactive->stack().empty());
    EXPECT_FALSE(m_interactive->topWindowIsWidget());
    EXPECT_EQ(uriChangedCount, 2); // opened and closed
    EXPECT_EQ(result.resolvedCount, 0);
    EXPECT_EQ(result.rejectedCount, 1);
    EXPECT_EQ(result.rejectCode, static_cast<int>(Ret::Code::Cancel));
}
}
