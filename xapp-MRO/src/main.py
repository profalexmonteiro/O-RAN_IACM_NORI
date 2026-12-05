# Imports dos arquivos locais
from .custom_xapp import XappMro

def launchXapp():
    """
    Ponto de entrada chamado pelo Dockerfile do xApp.
    """
    xapp_instance = XappMro() # Instancia o xApp
    xapp_instance.start() # Inicia o xApp em modo threaded

if __name__ == "__main__":
    launchXapp()