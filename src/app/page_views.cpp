#include "app/page_views.hpp"
#include "app/app_history_view.hpp"
#include "app/details_view.hpp"
#include "app/performance_view.hpp"
#include "app/processes_view.hpp"
#include "app/services_view.hpp"
#include "app/startup_view.hpp"
#include "app/users_view.hpp"
#include <stdexcept>

namespace TaskMambler {
namespace {

template <class TView>
TPageView& CreateClientView(Dcl::TTabSheet& Sheet, const TPageContext& Context)
{
    auto& View = Sheet.Create<TView>(Context);
    View.SetAlign(Dcl::TAlign::Client);
    View.SetParent(&Sheet);
    return View;
}

} // namespace

TPageView& CreatePageView(TPageId Page, Dcl::TTabSheet& Sheet, const TPageContext& Context)
{
    switch (Page) {
    case TPageId::Processes: return CreateClientView<TProcessesView>(Sheet, Context);
    case TPageId::Performance: return CreateClientView<TPerformanceView>(Sheet, Context);
    case TPageId::AppHistory: return CreateClientView<TAppHistoryView>(Sheet, Context);
    case TPageId::Startup: return CreateClientView<TStartupView>(Sheet, Context);
    case TPageId::Users: return CreateClientView<TUsersView>(Sheet, Context);
    case TPageId::Details: return CreateClientView<TDetailsView>(Sheet, Context);
    case TPageId::Services: return CreateClientView<TServicesView>(Sheet, Context);
    }
    throw std::invalid_argument("Unknown page.");
}

} // namespace TaskMambler
