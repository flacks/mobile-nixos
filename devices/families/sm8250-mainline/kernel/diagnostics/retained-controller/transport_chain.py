"""Compose real QCOM keeper/PCI/core bodies using shared synthetic leaves."""
from pathlib import Path
import re


def remove_function(text, name):
    m = re.search(r'(?m)^static [^;{}]*?\b' + name + r'\([^;{}]*\)\s*\{', text)
    assert m, name
    start, index, depth = m.start(), m.end(), 1
    quote, escape = None, False
    while depth:
        char = text[index]
        if quote:
            if escape:
                escape = False
            elif char == '\\':
                escape = True
            elif char == quote:
                quote = None
        elif char in ['"', "'"]:
            quote = char
        elif char == '{':
            depth += 1
        elif char == '}':
            depth -= 1
        index += 1
    return text[:start] + text[index:]


def compose(root, prefix, core, adapter, function):
    source = (root / 'drivers/pci/controller/dwc/pcie-qcom.c').read_text()
    controller = Path(__file__).with_name('bootstrap-controller.c').read_text().split('/* CONTROLLER BOOTSTRAP CODE */')[0]
    a = source.index('struct qcom_pcie_retained_bhi {')
    keeper = source[a:source.index('\n};', a)+3]
    controller = controller.replace('/* KEEPER STRUCT */', keeper)
    controller = controller.replace('static unsigned domain_users=1,group_refs,device_refs,allocations,frees,private_writes;', 'static unsigned domain_users=1,group_refs,device_refs,bhi_allocations,bhi_frees,private_writes;\nstatic bool master;\nstatic unsigned grant_calls,revoke_calls,bhi_calls;')
    controller = controller.replace('static struct iommu_group group;', 'static struct iommu_domain *active_domain=&domain;\nstatic struct iommu_group group;')
    controller = controller.replace('return is("foreign-domain")?&foreign:&domain;', 'return is("foreign-domain")?&foreign:active_domain;')
    controller = controller.replace('static void *kzalloc(', 'static void *bhi_kzalloc(')
    controller = controller.replace('#define kfree(p) free(p)', 'static void bhi_kfree(void *p){free(p);}')
    controller = controller.replace('static void *dma_alloc_coherent(', 'static void *bhi_dma_alloc_coherent(').replace('static void dma_free_coherent(', 'static void bhi_dma_free_coherent(')
    controller = controller.replace('allocations++;', 'bhi_allocations++;').replace(' frees++;', ' bhi_frees++;')
    controller = controller.replace('is("enable-ignored")', 'is("grant-ignored")')
    controller = controller.replace('is("revoke-ignored")', '(is("revoke-ignored")||is("revoke-abort-ignored")||is("revoke-abort-fails"))')
    controller = controller.replace('command=value;', 'command=value;\n master=!!(command&PCI_COMMAND_MASTER);')
    controller = controller.replace('if(is("readback-invalid")&&private_writes)', 'if((is("grant-readback-invalid")&&private_writes)||(is("revoke-readback-invalid")&&private_writes>1))')
    prefix = prefix.replace('struct device { int unused; void *data; };', '').replace('static struct device endpoint;', '').replace('&endpoint', '&endpoint.dev')
    # The shared controller supplies these device/domain definitions and leaves.
    for declaration in ['struct iommu_domain {int type;};', 'struct pci_dev {int token;};', 'static struct pci_dev ep;', 'static const char *testcase;']:
        assert declaration in adapter
        adapter = adapter.replace(declaration, '')
    for name in ['is','dev_get_drvdata','iommu_get_domain_for_dev','qcom_pcie_retained_bhi_prepare','qcom_pcie_retained_bhi_dma','qcom_pcie_retained_abort']:
        adapter = remove_function(adapter, name)
    adapter = adapter.replace('#define IOMMU_DOMAIN_DMA 1', '#define ep endpoint')
    adapter = adapter.replace('static struct iommu_domain domain={IOMMU_DOMAIN_DMA},other_domain={IOMMU_DOMAIN_DMA},*active_domain=&domain;', 'static struct iommu_domain other_domain={IOMMU_DOMAIN_DMA};')
    adapter = adapter.replace('retained_diagnostic_consumed,master;', 'retained_diagnostic_consumed;').replace('controller_calls,grant_calls,revoke_calls,abort_calls,bhi_calls,irq_depth,module_refs;', 'controller_calls,abort_calls,irq_depth,module_refs;')
    adapter = adapter.replace('&endpoint', '&endpoint.dev').replace('endpoint.data', 'endpoint.dev.data')
    adapter = adapter.replace('assert(d==&endpoint.dev);}', 'assert(d==&endpoint.dev||d==&host);}')
    qcom = '\n\n'.join(function(source,n) for n in ['qcom_pcie_retained_bhi_owner','qcom_pcie_retained_bhi_prepare','qcom_pcie_retained_bhi_dma','qcom_pcie_retained_abort'])
    actual = r"""
static int qcom_pcie_retained_perst(struct qcom_pcie *p,bool asserted)
{
 assert(p==&pcie&&asserted&&fenced&&!pcie.retained_config_valid);
 if(is("revoke-abort-ignored"))return -EIO;
 master=false;
 return is("abort-fails")||is("revoke-abort-fails")?-EIO:0;
}
#define kzalloc bhi_kzalloc
#define kfree bhi_kfree
#define dma_alloc_coherent bhi_dma_alloc_coherent
#define dma_free_coherent bhi_dma_free_coherent
#define qcom_pcie_retained_bhi_prepare actual_qcom_pcie_retained_bhi_prepare
#define qcom_pcie_retained_bhi_dma actual_qcom_pcie_retained_bhi_dma
#define qcom_pcie_retained_abort actual_qcom_pcie_retained_abort
/* ACTUAL QCOM FUNCTIONS */
#undef kzalloc
#undef kfree
#undef dma_alloc_coherent
#undef dma_free_coherent
#undef qcom_pcie_retained_bhi_prepare
#undef qcom_pcie_retained_bhi_dma
#undef qcom_pcie_retained_abort
static int qcom_pcie_retained_bhi_prepare(struct pci_dev *p,const void *data,size_t size,dma_addr_t *dma)
{assert(p==&endpoint&&!bhi_calls++);return actual_qcom_pcie_retained_bhi_prepare(p,data,size,dma);}
static int qcom_pcie_retained_bhi_dma(struct pci_dev *p,bool enable)
{assert(p==&endpoint&&!abort_calls);if(enable)grant_calls++;else revoke_calls++;return actual_qcom_pcie_retained_bhi_dma(p,enable);}
static int qcom_pcie_retained_abort(struct pci_dev *p)
{assert(p==&endpoint&&!abort_calls++);return actual_qcom_pcie_retained_abort(p);}
""".replace('/* ACTUAL QCOM FUNCTIONS */', qcom)
    # Insert actual QCOM functions before the actual PCI bootstrap invokes them.
    location = adapter.index('struct mhi_pci_retained_io {')
    adapter = adapter[:location] + actual + adapter[location:]
    main = adapter.index('int main(int argc,char **argv)')
    setup_end = adapter.index(' if(!strncmp(testcase,"cap-",4))',main)
    setup = adapter[main:setup_end]
    chain = Path(__file__).with_name('transport-chain.c').read_text().replace('/* CHAIN SETUP */', setup)
    adapter = adapter[:main] + chain
    return controller + prefix + core + adapter
