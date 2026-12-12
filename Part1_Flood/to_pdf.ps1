# Exports the report DOCX to PDF with Microsoft Word
$w = New-Object -ComObject Word.Application
$w.Visible = $false
$d = $w.Documents.Open("E:\PDC project\Part1_Flood\CCP_Part1_Design_Report_Flood_Routing.docx")
$d.SaveAs([ref]"E:\PDC project\Part1_Flood\CCP_Part1_Design_Report_Flood_Routing.pdf", [ref]17)
$n = $d.ComputeStatistics(2)
$d.Close(0); $w.Quit()
"pages=$n"
